-- test_wave_distributed.luau — Ace do hv-1 v1.4 ("Polimento e Distribuição").
--
-- Três arestas, cada uma medida:
--   1. Wave Editor    : wave montado por NODES (sem escrever JSON a mão) -> composer -> execução
--   2. Wave Cloud     : sync por delta com um origin HTTP (sobe o que diverge, baixa o que falta)
--   3. Wave Analytics : agregação dos eventos publicados + HUD no formato do contrato
--
-- Sai com "ACE DONE pass=N fail=M" (o gate lê esses números) e devolve R.
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("ACE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("ACE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

-- ============================ 0. HUD ============================
local HUD = { label = nil, mode = "console" }
do
    local ok, gui = pcall(function()
        local sg = Instance.new("ScreenGui"); sg.Name = "hv1_v14"
        local lb = Instance.new("TextLabel")
        lb.Size = UDim2.new(0, 520, 0, 22); lb.Text = "ANALYTICS: n/d"; lb.Parent = sg
        sg.Parent = game:GetService("Players").LocalPlayer:FindFirstChild("PlayerGui")
        return lb
    end)
    if ok and gui then HUD.label = gui; HUD.mode = "gui" end
end
local function hud_set(t)
    if HUD.label then pcall(function() HUD.label.Text = t end) end
    print("HUD " .. t)
end
print("ACE HUD_MODE=" .. HUD.mode)

-- ============================ 1. WAVE EDITOR (nodes) ============================
-- O usuário não digita JSON: ele conecta nodes. Aqui os nodes são criados pela MESMA API que o
-- painel usa (hv1.editor.*), e o resultado é o JSON que o composer consome.
hv1.editor.reset()
local n = hv1.editor.default()
check("editor.default", n == 3, tostring(n))

local id_tp = hv1.editor.add_node("teleport", 720, 80)   -- um 4o node, criado como o painel faria
check("editor.add_node", id_tp ~= nil and id_tp == 4, tostring(id_tp))
local ok_c, err_c = hv1.editor.connect(3, id_tp)          -- mirror -> teleport(novo)
check("editor.connect", ok_c == true, tostring(err_c))

local ok_v, msg_v = hv1.editor.validate()
check("editor.validate", ok_v == true, tostring(msg_v))
local ok_cyc, err_cyc = hv1.editor.connect(id_tp, 1)      -- fecha ciclo -> tem de recusar
check("editor.ciclo_recusado", ok_cyc == nil and tostring(err_cyc):find("E_CYCLE", 1, true) ~= nil, tostring(err_cyc))

local js = hv1.editor.to_composer_json()
check("editor.json", type(js) == "string" and #js > 100, type(js) == "string" and (#js .. " B") or "nil")
print("ACE EDITOR " .. hv1.editor.render():gsub("\n", " | "))

-- o wave do editor EXECUTA (editor -> composer -> VM)
hv1.telemetry.reset()
local core, cerr = hv1.composer.load(js, "editor_wave")
check("editor.wave_executa", core ~= nil, tostring(cerr))
if core then
    check("editor.primitivas", #core.primitives == 4, tostring(#core.primitives))
    core:tick(0.016)
end

-- ============================ 2. WAVE CLOUD (delta) ============================
-- Dois diretórios = duas máquinas. O origin vem por variável de ambiente (o gate sobe um).
local ROOT_A = "C:/hv/ace_cloud_a"
local ROOT_B = "C:/hv/ace_cloud_b"
local ORIGIN = hv1.env("HV1_CLOUD_ORIGIN") or "http://127.0.0.1:8797/"

local sync1 = hv1.cloud.sync(ROOT_A, ORIGIN)
check("cloud.primeiro_sync", sync1 ~= nil, sync1 and sync1.log or "nil")
print("ACE CLOUD " .. (sync1 and sync1.log or "-"))

local sync2 = hv1.cloud.sync(ROOT_A, ORIGIN)
check("cloud.delta_zero", sync2 ~= nil and sync2.uploaded == 0 and sync2.failed == 0,
      sync2 and string.format("up=%d unchanged=%d", sync2.uploaded, sync2.unchanged) or "nil")

local sync3 = hv1.cloud.sync(ROOT_B, ORIGIN)
check("cloud.maquina_b_baixa", sync3 ~= nil and sync3.downloaded >= 1,
      sync3 and string.format("down=%d", sync3.downloaded) or "nil")

-- ============================ 3. WAVE ANALYTICS ============================
local EVENTS = hv1.env("HV1_ANALYTICS_EVENTS") or "C:/hv/analytics/events"
local an = hv1.analytics.aggregate(EVENTS)
check("analytics.aggregate", an ~= nil, type(an) == "table" and (an.users .. " users") or "nil")
if an then
    check("analytics.tem_usuarios", an.users >= 1, tostring(an.users))
    check("analytics.tem_waves", an.waves >= 1, tostring(an.waves))
    check("analytics.cpu_numerico", type(an.avg_cpu_ms) == "number", tostring(an.avg_cpu_ms))
    local hud = hv1.analytics.hud()
    check("analytics.hud_formato", hud:find("^ANALYTICS: users=") == 1, hud)
    hud_set(hud)
end

print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R