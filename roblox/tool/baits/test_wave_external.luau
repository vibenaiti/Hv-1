-- test_wave_external.luau — Ace v1.8 ("Camada de Compatibilidade").
--
-- Um script EXTERNO (escrito para executor antigo: loadstring, require de caminho, GetService) é
-- ingerido pelo Wave Adapter: pre-processador por AST (aresta 1), interceptor de Core Runtime
-- (aresta 2) e modo parcial por flags (aresta 3).
--
-- Sai com "ACE DONE pass=N fail=M" (o gate lê esses números) e devolve R.
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("ACE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("ACE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

-- O modulo que o script externo pede vive no sandbox do executor (fs do hv-1): o Ace o cria antes,
-- para que o require mapeado resolva um modulo REAL (medido: 1 module resolved).
makefolder("lib")
writefile("lib/helper.luau", 'return { nome = "helper", valor = 7 }')

-- ============ 1. O SCRIPT EXTERNO (nao sabe nada do hv-1) ============
-- Usa as três APIs do mapeamento + escreve CFrame (gatilho do CFrame Lock) + cria GUI (gatilho do HUD).
local EXTERNO = [[
local Players = game:GetService("Players")
local helper = require("lib/helper")
local chunk = loadstring("return 40 + 2")
print("EXTERNO helper=" .. tostring(helper.nome) .. " valor=" .. tostring(helper.valor) .. " chunk=" .. tostring(chunk()))
local lp = Players and Players.LocalPlayer
if lp then
    local ch = lp.Character
    local hrp = ch and ch:FindFirstChild("HumanoidRootPart")
    if hrp then hrp.CFrame = CFrame.new(0, 100, 0) end
end
return chunk()
]]

-- script externo B: cria UI (gatilho do Telemetry HUD). No menu o `Instance.new` levanta por desenho
-- (sem heap de instancias); o que se mede aqui e' que a FEATURE foi injetada e caiu para console.
local EXTERNO_UI = [[
local chunk = loadstring("return 7")
local gui = Instance.new("ScreenGui")
gui.Name = "externo_ui"
return chunk()
]]
-- ============ 2. PRE-PROCESSADOR (AST) ============
local rep, aerr = hv1.adapter.analyze(EXTERNO)
check("adapter.analyze", rep ~= nil, tostring(aerr))
if rep then
    check("adapter.3_apis", rep.apis_mapped == 3, tostring(rep.apis_mapped))
    check("adapter.loadstring", rep.loadstring_calls == 1, tostring(rep.loadstring_calls))
    check("adapter.require", rep.require_calls == 1, tostring(rep.require_calls))
    check("adapter.getservice", rep.getservice_calls == 1, tostring(rep.getservice_calls))
    check("adapter.detecta_cframe", rep.uses_cframe == true, tostring(rep.uses_cframe))
    check("adapter.detecta_gui", rep.uses_gui == false, "script A nao cria UI (o B cria)")
    print(string.format("ACE ADAPTER apis=%d loadstring=%d require=%d getservice=%d cframe=%s gui=%s",
        rep.apis_mapped, rep.loadstring_calls, rep.require_calls, rep.getservice_calls,
        tostring(rep.uses_cframe), tostring(rep.uses_gui)))
end

-- mapeamento nao pode casar texto em comentario/literal: prova negativa
local FALSO = "-- loadstring(x) dentro de comentario\nlocal s = \"require(y)\"\nreturn 1\n"
local rf = hv1.adapter.analyze(FALSO)
check("adapter.nao_casa_comentario", rf ~= nil and rf.apis_mapped == 0, rf and tostring(rf.apis_mapped) or "nil")

-- ============ 3. INTERCEPTOR + EXECUCAO ============
local r = hv1.run(EXTERNO)
check("run.sem_undefined", r ~= nil and r.run_ok == true, r and tostring(r.run_ok) or "nil")

if r then
    check("run.modulo_resolvido", r.modules_resolved == 1, tostring(r.modules_resolved))
    check("run.getservice_roteado", r.services_hits >= 1, tostring(r.services_hits))
    check("interceptor.cframe_lock", r.cframe_lock == true, tostring(r.cframe_lock))
    check("interceptor.sem_telemetria_em_A", r.telemetry == false, "A nao cria GUI")
    check("interceptor.por_analise", r.decided_by == "analysis", tostring(r.decided_by))
    print(string.format("ACE INTERCEPTOR lock=%s telemetry=%s services_hits=%d modules=%d",
        tostring(r.cframe_lock), tostring(r.telemetry), r.services_hits, r.modules_resolved))
end
-- script B: gatilho de GUI; a falha esperada e' o proprio Instance.new no menu
local rb = hv1.run(EXTERNO_UI)
check("run_b.gui_injetada", rb ~= nil and rb.telemetry == true, rb and tostring(rb.telemetry) or "nil")
local hb = hv1.__adapter and hv1.__adapter.hud or nil
check("run_b.hud_ativo_console", hb ~= nil and hb.active == true and hb.mode == "console",
      hb and tostring(hb.mode) or "nil")
print("ACE HUD active=" .. tostring(hb and hb.active) .. " mode=" .. tostring(hb and hb.mode))
check("run_b.falha_esperada_no_instance", rb ~= nil and rb.run_ok == false, "sem heap de instancias no menu")

-- ============ 4. MODO PARCIAL (flags) ============
local rp = hv1.run(EXTERNO, { cframe_lock = false, telemetry = true })
check("partial.sem_lock", rp ~= nil and rp.cframe_lock == false, rp and tostring(rp.cframe_lock) or "nil")
check("partial.com_telemetria", rp ~= nil and rp.telemetry == true, rp and tostring(rp.telemetry) or "nil")
check("partial.decidido_por_flag", rp ~= nil and rp.decided_by == "flags", rp and tostring(rp.decided_by) or "nil")
check("partial.script_ainda_roda", rp ~= nil and rp.run_ok == true, rp and tostring(rp.run_ok) or "nil")
check("partial.modulo_resolvido", rp ~= nil and rp.modules_resolved == 1, rp and tostring(rp.modules_resolved) or "nil")
print(string.format("ACE PARTIAL lock=%s telemetry=%s ok=%s",
    tostring(rp and rp.cframe_lock), tostring(rp and rp.telemetry), tostring(rp and rp.run_ok)))

print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R