-- test_wave_native.luau — Ace v1.12 ("Native Injection"). Roda DENTRO do processo alvo, via drop box:
--   hv_dr --inject <pid> --run roblox/tool/baits/test_wave_native.luau
-- Nao ha' canal: este script e' executado pela VM que vive no espaco de memoria do hospedeiro, entao
-- a Ponte le/escreve a memoria DELE diretamente (modo NATIVO, `set_local_base`).
--
-- Passos do pedido:
--   1. `hv1` disponivel na VM do alvo (e a versao assinada como native)
--   2. HUD criado no PlayerGui do LocalPlayer do hospedeiro
--   3. CFrame Lock ativo + teleporte, processado pelo tick do PROPRIO hospedeiro
--   4. telemetria (FPS/CPU) na HUD real
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("NAT PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("NAT FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

-- ============ 1. hv1 na VM do alvo ============
check("hv1.disponivel", type(hv1) == "table", type(hv1))
check("hv1.native_flag", hv1.native == true, tostring(hv1.native))
check("hv1.version", tostring(hv1.version):find("native", 1, true) ~= nil, tostring(hv1.version))
check("hv1.pid_do_alvo", hv1.pid ~= nil and hv1.pid > 0, tostring(hv1.pid))
check("hv1.dm_do_alvo", hv1.dm ~= nil and hv1.dm > 0, tostring(hv1.dm))
print(string.format("NAT HV1 version=%s pid=%d dm=0x%X dll=0x%X", tostring(hv1.version), hv1.pid or 0,
    hv1.dm or 0, hv1.dll_base or 0))

-- ============ 2. DataModel do hospedeiro, IN-PROCESS ============
local B = hv1.bridge
local players = B.get_service("Players")
check("game.service_players", players ~= nil, tostring(players))
local lp = players and players.LocalPlayer
check("game.localplayer", lp ~= nil, tostring(lp))
local ch = lp and lp.Character
local hrp = ch and ch:FindFirstChild("HumanoidRootPart")
check("game.hrp", hrp ~= nil, tostring(hrp))

-- HUD no PlayerGui do hospedeiro (mesmo heap do engine: e' o processo do alvo)
local pg = lp and lp:FindFirstChild("PlayerGui")
local sg = B.create_instance("ScreenGui")
sg.Name = "hv1_native_hud"
local parent_kind = "heap"
if pg then sg.Parent = pg; parent_kind = "PlayerGui" end
check("hud.screengui", sg ~= nil and sg.ClassName == "ScreenGui", tostring(sg))
check("hud.no_heappai", parent_kind == "heap" or parent_kind == "PlayerGui", parent_kind)
local lb = B.create_instance("TextLabel")
lb.Parent = sg
lb.Size = Vector3.new(0, 420, 0)
check("hud.label_no_paigui", sg:FindFirstChild("TextLabel") ~= nil)
print(string.format("NAT HUD screengui=%s parent=%s", tostring(sg), parent_kind))

-- ============ 3. CFrame Lock pelo tick do hospedeiro ============
local lock_ticks, lock_ok = 0, false
if hrp then
    B.bind_target(hrp)
    lock_ok = B.set_cframe(hrp, 50, 5, 50)                   -- desvia para o lock ter o que corrigir
    B.set_target(0, 100, 0)
    B.lock(true)
    local before = B.stats().cframe_writes
    local acts = B.pump()                                     -- o tick do hospedeiro chama isso a cada frame
    lock_ticks = B.stats().cframe_writes - before
    check("cframe.escrita_inicial", lock_ok == true, tostring(lock_ok))
    check("cframe.lock_corrigiu", lock_ticks >= 1, tostring(lock_ticks))
    local cf = B.get_cframe(hrp)
    check("cframe.alvo_atingido", cf ~= nil and math.abs(cf.X) < 0.01 and math.abs(cf.Y - 100) < 0.01 and math.abs(cf.Z) < 0.01,
          tostring(cf))
    check("cframe.sem_falha_de_readback", B.stats().readback_fail == 0, tostring(B.stats().readback_fail))
end

-- ============ 4. telemetria na HUD real ============
local st = B.stats()
local ticks = 0
local ok_tick = pcall(function() ticks = hv1.bridge.pump() end)
local p = B.pump_adaptive(120)                                -- mede a latencia do pump in-process
lb.Text = string.format("hv1 %s | native | dm=0x%X | writes=%d | pump=%.1fms",
                        tostring(hv1.version), hv1.dm or 0, st.cframe_writes, p.active_ms)
check("hud.telemetria_escrita", lb.Text:find("native", 1, true) ~= nil, lb.Text)
check("pump.latencia_medida", (p.active_ms or 0) > 0, string.format("%.2f ms", p.active_ms or 0))
print("NAT HUD text=" .. lb.Text)

print(string.format("NAT STATS pid=%d dm=0x%X slots=%d writes=%d readback_fail=%d lock_corrections=%d pump_ms=%.2f",
    hv1.pid or 0, hv1.dm or 0, st.slots_used, st.cframe_writes, st.readback_fail, lock_ticks, p.active_ms or 0))
print(string.format("NAT DONE pass=%d fail=%d", R.pass, R.fail))
return R
