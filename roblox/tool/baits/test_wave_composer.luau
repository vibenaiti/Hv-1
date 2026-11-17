-- test_wave_composer.luau — Ace do hv-1 v1.2 ("Automação e Profundidade").
--
-- Três arestas, cada uma medida:
--   1. Wave Composer : JSON -> wave Luau executável, sem escrever Luau (3 primitivas)
--   2. Profiler HUD  : HV_CPU (ms/frame gastos DENTRO dos hooks) exibido e medido no stress
--   3. Community Hub : require("hv1://community/<autor>/<wave>")
--
-- Sai com "ACE DONE pass=N fail=M" no stdout (o gate lê esses números) e devolve R.
local R = { pass = 0, fail = 0 }

local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("ACE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("ACE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

-- ============================ 0. HUD ============================
-- Instance.new nao existe neste VM (manifesto: ABSENT desde a v1.0), entao o HUD cai para o console
-- e DIZ isso. Um HUD que finge existir seria pior que a ausencia dele.
local HUD = { label = nil, mode = "console" }
do
    local ok, gui = pcall(function()
        local sg = Instance.new("ScreenGui")
        sg.Name = "hv1_composer"
        local lb = Instance.new("TextLabel")
        lb.Size = UDim2.new(0, 420, 0, 22)
        lb.Text = "HV_CPU: n/d"
        lb.Parent = sg
        sg.Parent = game:GetService("Players").LocalPlayer:FindFirstChild("PlayerGui")
        return lb
    end)
    if ok and gui then HUD.label = gui; HUD.mode = "gui" end
end
local function hud_set(text)
    if HUD.label then pcall(function() HUD.label.Text = text end) end
    print("HUD " .. text)
end
print("ACE HUD_MODE=" .. HUD.mode)

-- ============================ 1. WAVE COMPOSER ============================
-- O usuário não escreve Luau: ele escreve este JSON. O composer injeta o Core Runtime e devolve
-- um script autocontido.
local JSON = table.concat({
    '{',
    '  "name": "ace_v12",',
    '  "primitives": [',
    '    { "kind": "teleport", "target": [0, 100, 0], "lock": true },',
    '    { "kind": "afk", "interval": 5, "action": "jump" },',
    '    { "kind": "mirror", "players": true, "hud": false }',
    '  ]',
    '}',
}, "\n")

local wrote_ok, wrote_err = writefile("waves/ace_v12.json", JSON)
check("composer.json_gravado", wrote_ok ~= nil and wrote_ok ~= false, tostring(wrote_err))

local core, cerr = hv1.composer.load_file("waves/ace_v12.json")
check("composer.load_file", core ~= nil, tostring(cerr))
if core then
    check("composer.nome", core.name == "ace_v12", tostring(core.name))
    check("composer.3_primitivas", #core.primitives == 3, tostring(#core.primitives))
    local kinds = {}
    for _, p in ipairs(core.primitives) do kinds[#kinds + 1] = p.kind end
    check("composer.primitivas_corretas", table.concat(kinds, ",") == "teleport,afk,mirror", table.concat(kinds, ","))
    local src = hv1.composer.from_json(JSON, "ace_v12")
    check("composer.core_runtime_inlined", type(src) == "string" and src:find("Core Runtime hv-1", 1, true) ~= nil,
          type(src) == "string" and (#src .. " B") or "nil")
    local st, why = core:start()
    print(string.format("ACE composer.start=%s why=%s", tostring(st), tostring(why)))
end

-- ============================ 2. PROFILER / HV_CPU ============================
hv1.profiler.reset()
local frames, worst = 0, 0.0
local N_FRAMES = 20
local STRESS_PER_FRAME = 100          -- 100 operações de wave por frame (o "stress test")
for f = 1, N_FRAMES do
    hv1.profiler.frame()               -- fecha o frame anterior (frame_ms = relógio entre frames)
    for i = 1, STRESS_PER_FRAME do
        if core then core:tick(0.016) end   -- teleport/afk/mirror: passa pelo pcall interceptado
    end
    local rep = hv1.profiler.report()
    frames = rep.frames
    if f > 1 and rep.cpu_ms > worst then worst = rep.cpu_ms end
    if f % 5 == 0 then hud_set(core and core:hud() or hv1.profiler.hud()) end
end

local rep = hv1.profiler.report()
hud_set(hv1.profiler.hud())
print(string.format("ACE HV_CPU=%.3fms/frame max=%.3fms frame_ms=%.3f overhead=%.2f%% frames=%d",
    rep.cpu_ms, rep.cpu_ms_max, rep.frame_ms, rep.overhead_pct, rep.frames))
check("profiler.frames_medidos", rep.frames >= 10, tostring(rep.frames))
check("profiler.pcall_contado", rep.hooks.pcall.calls > 0, tostring(rep.hooks.pcall.calls))
check("profiler.hv_cpu_abaixo_de_2ms", rep.cpu_ms < 2.0, string.format("%.3f ms", rep.cpu_ms))
check("profiler.hud_formato", hv1.profiler.hud():find("HV_CPU: ") == 1, hv1.profiler.hud())

-- stress isolado: 100 chamadas no caminho quente, custo medido (µs por chamada)
local st = hv1.profiler.stress(STRESS_PER_FRAME)
print(string.format("ACE STRESS n=%d total=%.3fms per_call=%.2fus", st.n, st.total_ms, st.per_call_us))
check("profiler.stress_medido", st.n == STRESS_PER_FRAME and st.total_ms >= 0, string.format("%.3fms", st.total_ms))

-- detalhe por hook (o relatório do v1.2 pede o custo de CADA um)
for _, name in ipairs({ "pcall", "xpcall", "require", "heartbeat" }) do
    local h = rep.hooks[name]
    if h then print(string.format("ACE HOOK %s calls=%d total=%.3fms max=%.3fus",
        name, h.calls, h.total_ms, h.max_ms * 1000)) end
end

-- ============================ 3. COMMUNITY HUB ============================
local okc, cw = pcall(require, "hv1://community/top_developer/ultimate_afk")
check("community.require", okc, tostring(cw))
if okc then
    check("community.nome", cw.name == "ultimate_afk", tostring(cw.name))
    check("community.autor", cw.author == "top_developer", tostring(cw.author))
    print("ACE " .. cw.run(3))
    local s = hv1.marketplace.status()
    check("community.cacheado", s.bytes > 0, string.format("%d B em %s", s.bytes, tostring(s.path)))
    check("community.caminho_por_autor", tostring(s.path):find("community", 1, true) ~= nil, tostring(s.path))
end

print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R