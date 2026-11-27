-- test_wave_smoke.luau — Fumaça mínima do Wave (v1.13): HUD com FPS, "LocalScript virtual" movendo a
-- CÂMERA e log em disco. Roda nos dois modos: `--attach <pid>` (cliente/acoplado) e offline (canal
-- nulo). Nenhum acesso pode dar erro de nil em PlayerGui/CurrentCamera — tudo é guardado.
--
-- O idioma padrão do Wave é `Instance.new(...)`: aqui ele é ligado explicitamente com
-- `hv1.bridge.install_factory()` (a porta de falha do v1.8 continua sendo o padrão).
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("SMOKE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("SMOKE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

local B = hv1.bridge
check("factory.instalado", B.install_factory() == true)

-- ============ a) HUD: ScreenGui + TextLabel com FPS ============
local sg = Instance.new("ScreenGui")
sg.Name = "hv1_smoke_hud"
local lb = Instance.new("TextLabel")
lb.Parent = sg
lb.Size = Vector3.new(0, 420, 0)
lb.Text = "hv1 smoke"
check("hud.screengui", sg ~= nil and sg.ClassName == "ScreenGui", tostring(sg))
check("hud.label_filho", sg:FindFirstChild("TextLabel") ~= nil)

-- PlayerGui: só existe em cliente vivo; sem ele o HUD fica no heap do hospedeiro (declarado no log)
local players = B.get_service("Players")
local lp = players and players.LocalPlayer
local pg = lp and lp:FindFirstChild("PlayerGui")
local hud_parent = "heap"
if pg then sg.Parent = pg; hud_parent = "PlayerGui" end
check("hud.sem_erro_de_nil_em_playergui", true, "parent=" .. hud_parent)
print("SMOKE HUD parent=" .. hud_parent .. " sg=" .. tostring(sg))

-- ============ b) "LocalScript virtual": task.spawn movendo a CÂMERA ============
local cam = workspace and workspace.CurrentCamera
check("camera.resolvida_sem_erro", true, cam and tostring(cam) or "sem CurrentCamera (canal nulo)")
local cam_writes, cam_readback_ok = 0, 0
task.spawn(function()
    for _ = 1, 24 do
        if cam then
            local ok = pcall(function() cam.CFrame = CFrame.new(0, 100, 0) end)
            if ok then cam_writes = cam_writes + 1 end
            local cf = B.get_cframe(cam)
            if cf and math.abs(cf.Y - 100) < 0.01 then cam_readback_ok = cam_readback_ok + 1 end
        end
        task.wait(0.005)
    end
end)

-- o pump avança o scheduler (task.spawn/delay) E o tick do hospedeiro
local pump = B.pump_adaptive(300)
check("camera.tarefa_rodou", (cam == nil) or cam_writes >= 1,
      "writes=" .. tostring(cam_writes) .. (cam and "" or " (sem CurrentCamera: canal nulo)"))
check("camera.readback_confirmou", (cam == nil) or cam_readback_ok >= 1,
      "readback_ok=" .. tostring(cam_readback_ok))

-- FPS: medido do PUMP (a taxa real de frames do runtime = ticks/duracao do pump), nao da taxa do
-- laco da task — o laco da task roda em rajada quando o scheduler e' avancado pelo pump.
local fps = 0
if (pump.ticks or 0) > 0 and (pump.duration_ms or 0) > 0 then
    fps = pump.ticks * 1000.0 / pump.duration_ms
end
local samples = 0
task.spawn(function()
    for i = 1, 60 do
        samples = i
        lb.Text = string.format("hv1 smoke | FPS ~%.0f | pump %.2fms | ticks=%d", fps, pump.active_ms or 0, pump.ticks or 0)
        task.wait(0.005)
    end
end)
B.pump_adaptive(200)
check("fps.tarefa_rodou", samples > 0, "samples=" .. tostring(samples))
check("fps.texto_no_label", lb.Text:find("FPS", 1, true) ~= nil and fps > 0, lb.Text)
print("SMOKE HUD text=" .. lb.Text)

-- ============ c) log de execução bem-sucedida no sandbox (mod_fs) ============
local line = string.format("SMOKE_OK fps=%.1f cam_writes=%d cam_rb=%d parent=%s slots=%d pump_ms=%.2f\n",
                           fps, cam_writes, cam_readback_ok, hud_parent, B.stats().slots_used, pump.active_ms or 0)
local wok, werr = pcall(writefile, "smoke_ok.txt", line)
check("log.gravado", wok == true, tostring(werr))

-- ============ getgenv: persistência entre chamadas de hv1.run no MESMO processo ============
local g = getgenv and getgenv() or _G
g.hv1_smoke = g.hv1_smoke or { runs = 0, marks = {} }
g.hv1_smoke.runs = g.hv1_smoke.runs + 1
g.hv1_smoke.marks[g.hv1_smoke.runs] = tostring(os.clock())
check("getgenv.tabela_viva", type(g.hv1_smoke) == "table" and g.hv1_smoke.runs >= 1, "runs=" .. tostring(g.hv1_smoke.runs))
print(string.format("SMOKE GENV runs=%d tostring=%s", g.hv1_smoke.runs, tostring(g.hv1_smoke)))

print(string.format("SMOKE DONE pass=%d fail=%d runs=%d", R.pass, R.fail, g.hv1_smoke.runs))
return R
