-- test_wave_resilient_v13.luau — Ace do hv-1 v1.3 ("Resiliência e Segurança").
--
-- Por que este arquivo nao se chama test_wave_resilient.luau: esse nome ja' e' o Ace da v1.0
-- (HUD FPS + drift + stress de teleport) e esta' PINADO pelo verify-prod.sh (§5x, check
-- "Ace v1.0 compila"), que exige o arquivo byte-a-byte compilavel naquele caminho. Sobrescrever
-- apagaria o artefato historico e mudaria o sentido de um check da suite de 228 sem mudar a contagem.
--
-- Tres arestas do v1.3, cada uma medida:
--   1. Integrity Verifier : SHA256 do binario x baseline da build
--   2. Wave Sandbox       : wave hostil roda em ambiente restrito e e' BLOQUEADO com erro nomeado
--   3. Wave Telemetry     : uso por primitiva, com o HUD no formato do contrato
--
-- Sai com "ACE DONE pass=N fail=M" (o gate le esses numeros) e devolve R.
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
        local sg = Instance.new("ScreenGui")
        sg.Name = "hv1_v13"
        local lb = Instance.new("TextLabel")
        lb.Size = UDim2.new(0, 460, 0, 22)
        lb.Text = "TELEMETRY: n/d"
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

-- ============================ 1. INTEGRITY VERIFIER ============================
local ok_i, verdict = hv1.integrity.verify()
check("integrity.ok", ok_i == true, tostring(verdict))
check("integrity.veredito", type(verdict) == "string" and verdict:find("SECURITY_OK", 1, true) == 1, tostring(verdict))
local st = hv1.integrity.status()
check("integrity.sha256_64", type(st.sha256) == "string" and #st.sha256 == 64, tostring(st.sha256))
check("integrity.baseline_bate", st.sha256 == st.baseline_sha256,
      tostring(st.sha256) .. " vs " .. tostring(st.baseline_sha256))
hud_set(verdict)

-- ============================ 2. WAVE SANDBOX ============================
-- wave HOSTIL: tenta os.execute e, na sequencia, o fs do executor
local HOSTILE = table.concat({
    'local a = 1',
    'os.execute("dir")',            -- linha 2: tem de morrer aqui
    'return a + 1',
}, "\n")
local rh, eh = hv1.sandbox.run(HOSTILE, "hostil")
check("sandbox.hostil_bloqueado", rh ~= nil and rh.ok == false, tostring(rh and rh.status))
check("sandbox.violacao_nomeada",
      type(eh) == "string" and eh:find("SANDBOX_VIOLATION: os.execute is not allowed in the Wave Sandbox", 1, true) ~= nil,
      tostring(eh))
check("sandbox.status_violacao", rh ~= nil and rh.status == 2, tostring(rh and rh.status))

-- segunda tentativa: API do executor (fs) tambem tem de estar fora
local r2, e2 = hv1.sandbox.run('writefile("escape.txt", "x")', "hostil2")
check("sandbox.fs_bloqueado", r2 ~= nil and r2.ok == false and tostring(e2):find("SANDBOX_VIOLATION", 1, true) ~= nil,
      tostring(e2))

-- wave BOM roda e o print e' capturado
local rg, eg = hv1.sandbox.run('print("ola-sandbox") return 40 + 2', "bom")
check("sandbox.bom_roda", rg ~= nil and rg.ok == true, tostring(eg))
check("sandbox.print_capturado", rg ~= nil and rg.logs and rg.logs[1] == "ola-sandbox",
      rg and tostring(rg.logs[1]) or "sem log")

-- teto de tempo: `while true do end` NAO e' interrompivel in-process nesta build do Luau (medido: o
-- callbacks->interrupt nao dispara em back-edge de laco). O teto duro e' por processo filho:
-- run_guarded() mata o filho no prazo e o host sobrevive.
local rt, et = hv1.sandbox.run_guarded('while true do end', 150)
check("sandbox.timeout_kill", rt ~= nil and rt.ok == false and rt.killed == true,
      string.format("status=%s killed=%s ms=%.0f", tostring(rt and rt.status), tostring(rt and rt.killed), rt and rt.ms or -1))
check("sandbox.timeout_nomeado", tostring(et):find("SANDBOX_TIMEOUT", 1, true) ~= nil, tostring(et))
check("sandbox.host_sobreviveu", hv1.integrity.verify() == true, "host ainda responde apos o kill")

local sb = hv1.sandbox.status()
check("sandbox.lista_permissao", type(sb.denied_globals) == "table" and #sb.denied_globals > 10,
      #(sb.denied_globals or {}) .. " globais negados")

-- ============================ 3. WAVE TELEMETRY ============================
-- 50 execucoes de teleport e 20 de afk, em waves separados para a contagem ser exata
hv1.telemetry.reset()
local W_TELEPORT = '{"name":"t50","primitives":[{"kind":"teleport","target":[0,100,0],"lock":true}]}'
local W_AFK      = '{"name":"a20","primitives":[{"kind":"afk","interval":1,"action":"jump"}]}'
local ct = hv1.composer.load(W_TELEPORT, "t50")
local ca = hv1.composer.load(W_AFK, "a20")
check("telemetry.waves_carregados", ct ~= nil and ca ~= nil, tostring(ct) .. "/" .. tostring(ca))
if ct then for _ = 1, 50 do ct:tick(0.016) end end
if ca then for _ = 1, 20 do ca:tick(0.016) end end

local rep = hv1.telemetry.report()
check("telemetry.teleport_50", rep.teleport == 50, tostring(rep.teleport))
check("telemetry.afk_20", rep.afk == 20, tostring(rep.afk))
check("telemetry.mirror_0", (rep.mirror or 0) == 0, tostring(rep.mirror))
local hudtxt = hv1.telemetry.hud()
check("telemetry.hud_contrato", hudtxt == "TELEMETRY: teleport=50, afk=20, mirror=0", hudtxt)
hud_set(hudtxt)
print("ACE TELEMETRY " .. hudtxt)

local top = hv1.telemetry.top(3)
check("telemetry.top3", type(top) == "table" and top[1] and top[1].kind == "teleport" and top[1].count == 50,
      type(top) == "table" and (top[1] and top[1].kind .. "=" .. top[1].count) or "sem top")
if type(top) == "table" then
    local parts = {}
    for i = 1, #top do parts[#parts + 1] = top[i].kind .. "=" .. top[i].count end
    print("ACE TOP3 " .. table.concat(parts, ","))
end

print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R