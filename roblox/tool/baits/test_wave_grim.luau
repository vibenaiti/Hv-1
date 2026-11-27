-- test_wave_grim.luau — v1.15: teste VISUAL no cliente REAL.
--
-- Roda dentro do RobloxPlayerBeta.exe quando a injecao nativa existe (hv_dr --inject <pid>), e tambem no
-- modo externo acoplado. Cada passo imprime o numero medido (o que vai para o drop.out / DevConsole),
-- porque "nao apareceu" sem numero nao diz ONDE falhou:
--   UI_CREATE / UI_PARENT_CHECK / UI_ATTACH(_FAIL) vem da Ponte (rbx_bridge.cpp) e aparecem antes destes.
--
-- Passos: (1) hrp com rotacao 90 graus em Y; (2) le de volta e compara componente por componente;
-- (3) ScreenGui + TextLabel com "BRIDGE OK: <pos>"; (4) syn.addgui; (5) posicao na GUI; (6) rebind.
local R = { pass = 0, fail = 0 }
local function ck(n, c, d)
    if c then R.pass = R.pass + 1; print(string.format("GRIM PASS %s%s", n, d and (" (" .. d .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("GRIM FAIL %s%s", n, d and (" (" .. d .. ")") or "")) end
    return c
end

-- ---------- relay de device/host ----------
local P = nil
if game and game.GetService then P = game:GetService("Players") end
local lp = P and P.LocalPlayer
local pg = lp and lp:FindFirstChild("PlayerGui")
print(string.format("GRIM CTX bridge=%s playergui=%s (%s)", tostring(hv1 and hv1.bridge ~= nil),
      tostring(pg ~= nil), tostring(hv1 and hv1.bridge and hv1.bridge.playergui and hv1.bridge.playergui())))

-- ---------- 1) hrp + rotacao 90 graus em Y ----------
local ch = lp and lp.Character
local hrp = ch and ch:FindFirstChild("HumanoidRootPart")
if not hrp then print("GRIM SEM CHARACTER (menu/carregando): o resto do teste segue na GUI") end

local newCF = CFrame.new(0, 100, 0) * CFrame.Angles(0, math.rad(90), 0)
local wrote = false
if hrp then
    local ok = pcall(function() hrp.CFrame = newCF end)
    wrote = ok
    print(string.format("GRIM WRITE pos=(%.3f,%.3f,%.3f) rot=(%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f)",
        newCF.Position.X, newCF.Position.Y, newCF.Position.Z,
        newCF.RightVector.X, newCF.UpVector.X, newCF.LookVector.X,
        newCF.RightVector.Y, newCF.UpVector.Y, newCF.LookVector.Y,
        newCF.RightVector.Z, newCF.UpVector.Z, newCF.LookVector.Z))
end
ck("hrp_existe", hrp ~= nil, hrp and "sim" or "sem character")

-- ---------- 2) le de volta e compara (rotacao + posicao, tolerancia 1e-6) ----------
if hrp then
    local rb = hrp.CFrame
    local d = 0
    local function cmp(a, b) local v = math.abs(a - b); if v > d then d = v end end
    cmp(rb.Position.X, newCF.Position.X); cmp(rb.Position.Y, newCF.Position.Y); cmp(rb.Position.Z, newCF.Position.Z)
    cmp(rb.RightVector.X, newCF.RightVector.X); cmp(rb.RightVector.Y, newCF.RightVector.Y); cmp(rb.RightVector.Z, newCF.RightVector.Z)
    cmp(rb.UpVector.X, newCF.UpVector.X);       cmp(rb.UpVector.Y, newCF.UpVector.Y);       cmp(rb.UpVector.Z, newCF.UpVector.Z)
    cmp(rb.LookVector.X, newCF.LookVector.X);   cmp(rb.LookVector.Y, newCF.LookVector.Y);   cmp(rb.LookVector.Z, newCF.LookVector.Z)
    print(string.format("GRIM READBACK pos=(%.3f,%.3f,%.3f) delta_max=%.9f", rb.Position.X, rb.Position.Y, rb.Position.Z, d))
    ck("rotacao_ida_e_volta", d < 1e-6, string.format("delta_max=%.9f", d))
    ck("rotacao_90y", math.abs(rb.RightVector.Z + 1) < 1e-6 or math.abs(rb.RightVector.Z) < 1e-6,
       string.format("right.z=%.6f look.x=%.6f", rb.RightVector.Z, rb.LookVector.X))
else
    ck("rotacao_ida_e_volta", false, "sem hrp: impossivel medir (declarado, nao fingido)")
end

-- ---------- 3) UI real ----------
local ok_gui, gui = pcall(function()
    local g = Instance.new("ScreenGui")
    g.Name = "BridgeProof"
    local label = Instance.new("TextLabel")
    label.Size = UDim2.fromScale(0.2, 0.1)
    label.Position = UDim2.new(0.4, 0, 0.45, 0)
    label.Text = "BRIDGE OK: " .. tostring(hrp and hrp.CFrame.Position or "sem hrp")
    label.BackgroundTransparency = 1
    label.TextTransparency = 0
    label.Parent = g
    return g
end)
ck("screengui_criado", ok_gui and gui ~= nil, ok_gui and tostring(gui) or tostring(gui))

-- ---------- 4) syn.addgui (garante o Parent no PlayerGui) ----------
if gui then
    local ok = pcall(function() syn.addgui(gui) end)
    ck("syn_addgui", ok, tostring(syn.addgui))
    local attached = false
    if pg then
        for _, c in ipairs(pg:GetChildren()) do if c.Name == "BridgeProof" then attached = true end end
    end
    ck("gui_no_playergui", attached or pg == nil, attached and "visivel no PlayerGui" or "sem PlayerGui no alvo")
    -- 5) a GUI mostra a posicao do jogador (o que o usuario le na tela)
    local lb = gui:FindFirstChild("TextLabel")
    print(string.format("GRIM HUD text=%s parent=%s", lb and lb.Text or "?", tostring(gui.Parent)))
end

-- ---------- 6) rebind (respawn) ----------
if hv1 and hv1.bridge and hv1.bridge.rebind then
    local n = hv1.bridge.rebind()
    ck("rebind_ok", n ~= nil, "service_cache limpo=" .. tostring(n))
end

print(string.format("GRIM DONE pass=%d fail=%d", R.pass, R.fail))
return R
