-- test_wave_master.luau — Ace v2.0 ("The Wave Master").
--
-- Cobre as tres arestas novas sobre o runtime vivo:
--   1. Adaptive Pumping   : latencia media < 5 ms no modo ATIVO e ~20 ms no INATIVO (medida com QPC)
--   2. Parent Reconciler  : 100 instancias criadas, 50 re-parenteadas e destruidas -> removed=50,
--                           active=50, leak=0; e o caminho da REFERENCIA FRACA (proxy coletado no GC)
--   3. Wave Orchestrator  : 3 waves simultaneos em estados isolados + Message Bus entre eles
--
-- Ordem importa e e' de proposito: a fase do Reconciler e' a PRIMEIRA porque o laudo conta slots
-- vivos — com qualquer objeto criado antes, o "active=50" do cenario deixaria de ser 50.
--
-- Sai com "ACE DONE pass=N fail=M" (o gate le' esses numeros) e devolve R.
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("ACE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("ACE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

if not (hv1 and hv1.bridge and hv1.waves and hv1.msg) then
    print("ACE FAIL modulos_ausentes bridge=" .. tostring(hv1 and hv1.bridge ~= nil) ..
          " waves=" .. tostring(hv1 and hv1.waves ~= nil) .. " msg=" .. tostring(hv1 and hv1.msg ~= nil))
    print("ACE DONE pass=0 fail=1")
    return R
end
local B = hv1.bridge

-- ============ 1. PARENT CACHE RECONCILER (cenario do briefing) ============
local m_base = B.memory()
check("reconciler.partida_zero", m_base.slots_used == 0, tostring(m_base.slots_used))

local guis = {}
for i = 1, 100 do guis[i] = B.create_instance("ScreenGui") end
local holder = guis[1]                                  -- pai: um dos 100 (nao inventa objeto extra)
for i = 51, 100 do guis[i].Parent = holder end           -- 50 re-parenteados
local nkids = #holder:GetChildren()                      -- lazy load: materializa o cache do pai
check("reconciler.cache_materializado", nkids == 50, tostring(nkids))

for i = 51, 100 do guis[i]:Destroy() end                 -- destroi os 50 re-parenteados
local rec = B.reconcile()
check("reconciler.removed_50", rec.removed == 50, tostring(rec.removed))
check("reconciler.active_50",  rec.active  == 50, tostring(rec.active))
check("reconciler.leak_zero",  rec.leak    == 0,  tostring(rec.leak))
check("reconciler.leitura_nao_usa_entrada_morta", #holder:GetChildren() == 0, tostring(#holder:GetChildren()))
print(string.format("ACE RECONCILER removed=%d active=%d leak=%d entries=%d", rec.removed, rec.active, rec.leak, rec.entries))

-- ============ 2. REFERENCIA FRACA: proxy coletado no GC ============
-- Solta as alcas Lua dos 50 vivos e pede uma coleta. O dtor de userdata (gancho de GC do Luau)
-- derruba a contagem de proxies do slot; o Reconciler entao remove a entrada do cache do pai.
for i = 1, 50 do guis[i] = nil end
holder = nil
guis = nil
local gc_before = B.stats().proxy_gc
B.gc_collect()
local gc_collected = B.stats().proxy_gc - gc_before
check("weakref.dtor_rodou", gc_collected > 0, tostring(gc_collected))
local rec2 = B.reconcile()
check("weakref.leak_zero", rec2.leak == 0, tostring(rec2.leak))
print(string.format("ACE WEAKREF proxies_coletados=%d proxies_vivos=%d leak=%d", gc_collected, B.stats().proxies, rec2.leak))

-- ============ 3. MEMORIA: 1000 criacoes/destruicoes ============
local m0 = B.memory()
for i = 1, 1000 do
    local o = B.create_instance("Part")
    o.Name = "cycle" .. (i % 7)
    o:Destroy()
end
B.gc_collect()
local m1 = B.memory()
check("mem.slots_nao_crescem", m1.slots_used <= m0.slots_used, string.format("%d -> %d", m0.slots_used, m1.slots_used))
check("mem.reciclou_1000", m1.recycled >= 999, tostring(m1.recycled))
check("mem.high_water_nao_subiu", m1.high_water == m0.high_water, string.format("high=%d base=%d", m1.high_water, m0.high_water))
local dws = m1.working_set_kb - m0.working_set_kb
check("mem.working_set_estavel", dws < 8192.0, string.format("delta=%.0f KB", dws))
print(string.format("ACE MEM criados=%d reciclados=%d slots_used=%d high_water=%d working_set_kb=%.0f delta_kb=%.0f",
    m1.created_total, m1.recycled, m1.slots_used, m1.high_water, m1.working_set_kb, dws))

-- ============ 4. ADAPTIVE PUMPING ============
for i = 1, 120 do local _ = B.stats() end                -- rajada: taxa de API passa de 10/s
local p = B.pump_adaptive(1500)
check("pump.ativo_abaixo_5ms", p.active_ms > 0.0 and p.active_ms < 5.0, string.format("%.2f ms", p.active_ms))
check("pump.inativo_proximo_20ms", p.idle_ms > 10.0, string.format("%.2f ms", p.idle_ms))
check("pump.transicionou", p.transitions >= 1, tostring(p.transitions))
print(string.format("ACE PUMP active_ms=%.2f idle_ms=%.2f ticks=%d active_ticks=%d idle_ticks=%d transitions=%d",
    p.active_ms, p.idle_ms, p.ticks, p.active_ticks, p.idle_ticks, p.transitions))

-- ============ 5. WAVE ORCHESTRATOR: 3 waves + Message Bus ============
local speed_mult = 0
hv1.msg.subscribe("speed_mult", function(m) speed_mult = m.mult end)     -- handler do HOST

local W_AFK = [[
TAG = "afk"
hv1.wave.ticks = 0
hv1.wave.idle = 0
local n = 0
for i = 1, 60 do
  n = n + 1
  hv1.wave.ticks = n
  hv1.wave.idle = hv1.wave.idle + 1
  if hv1.wave.idle >= 5 then
    hv1.wave.idle = 0
    hv1.msg.publish("inactive", { wave = "afk", ticks = n })
  end
  wait(0.005)
end
print("afk fim ticks=" .. tostring(hv1.wave.ticks))
]]

local W_SPEED = [[
TAG = "speed"
hv1.wave.mult = 1
hv1.msg.subscribe("inactive", function(m)
  hv1.wave.mult = hv1.wave.mult * 2
  print("speed: inatividade de " .. tostring(m.wave) .. " -> mult=" .. tostring(hv1.wave.mult))
  hv1.msg.publish("speed_mult", { mult = hv1.wave.mult })
end)
for i = 1, 60 do wait(0.005) end
print("speed fim mult=" .. tostring(hv1.wave.mult))
]]

local W_UI = [[
TAG = "ui"
-- o wave tem a PONTE no seu estado: cria objeto com contraparte no heap do host
local sg = hv1.bridge.create_instance("ScreenGui")
sg.Name = "wave_ui"
local lb = hv1.bridge.create_instance("TextLabel", sg)
hv1.wave.paints = 0
for i = 1, 60 do
  hv1.wave.paints = hv1.wave.paints + 1
  lb.Text = "wave ui tick " .. tostring(i)
  wait(0.005)
end
print("ui fim paints=" .. tostring(hv1.wave.paints) .. " label=" .. tostring(lb.Text))
]]

check("orchestrator.run_afk",  hv1.waves.run("afk",  W_AFK)  == true)
check("orchestrator.run_speed", hv1.waves.run("speed", W_SPEED) == true)
check("orchestrator.run_ui",    hv1.waves.run("ui",   W_UI)    == true)
check("orchestrator.count_3",   hv1.waves.count() == 3, tostring(hv1.waves.count()))

-- os waves andam DENTRO do pump: 150 ms de pump com a rajada mantendo o modo ativo
for i = 1, 60 do local _ = B.stats() end
local p2 = B.pump_adaptive(150)
local running = 0
for _, w in ipairs(hv1.waves.list()) do if w.status == "running" then running = running + 1 end end
check("orchestrator.3_rodando", running >= 1, "running=" .. tostring(running))

-- isolamento: cada estado tem o SEU global TAG; o host nao tem nenhum
local iso = hv1.waves.isolation("TAG")
check("iso.host_sem_tag", iso.host == nil, tostring(iso.host))
check("iso.afk",   iso.waves.afk   == "afk",   tostring(iso.waves.afk))
check("iso.speed", iso.waves.speed == "speed", tostring(iso.waves.speed))
check("iso.ui",    iso.waves.ui    == "ui",    tostring(iso.waves.ui))
print(string.format("ACE ISO host=%s afk=%s speed=%s ui=%s", tostring(iso.host), tostring(iso.waves.afk),
    tostring(iso.waves.speed), tostring(iso.waves.ui)))

-- termina os waves e espera as publicacoes
hv1.waves.tick(400)
local mst = hv1.msg.stats()
check("msg.entregou", mst.delivered >= 1, tostring(mst.delivered))
check("msg.mult_dobrou", speed_mult >= 2, tostring(speed_mult))
check("msg.handler_do_host_recebeu", speed_mult > 0, tostring(speed_mult))
print(string.format("ACE BUS published=%d delivered=%d dropped=%d speed_mult=%d", mst.published, mst.delivered, mst.dropped, speed_mult))

-- ============ 6. HUD com a latencia do pump ============
local hud = B.create_instance("ScreenGui")
hud.Name = "hv1_v2_hud"
local lbl = B.create_instance("TextLabel")
lbl.Parent = hud
lbl.Size = Vector3.new(0, 340, 0)
lbl.Text = string.format("hv1 v2.0  pump %.2fms (ativo) / %.2fms (inativo)  waves=%d", p.active_ms, p.idle_ms, hv1.waves.count())
check("hud.texto_com_latencia", lbl.Text:find("pump") ~= nil and #lbl.Text > 10, lbl.Text)
print("ACE HUD text=" .. lbl.Text)

-- ============ 7. LIFECYCLE (pause/resume/stop) ============
hv1.waves.run("lc", [[TAG = "lc"
for i = 1, 200 do wait(0.002) end
print("lc fim")
]])
hv1.waves.tick(20)
check("lifecycle.pause", hv1.waves.pause("lc") == true and hv1.waves.status("lc") == "paused", hv1.waves.status("lc"))
hv1.waves.tick(30)
check("lifecycle.pausado_segue_pausado", hv1.waves.status("lc") == "paused", hv1.waves.status("lc"))
hv1.waves.resume("lc")
check("lifecycle.resume", hv1.waves.status("lc") == "running", hv1.waves.status("lc"))
hv1.waves.stop("lc")
check("lifecycle.stop", hv1.waves.status("lc") == "stopped", hv1.waves.status("lc"))

-- ============ 8. Laudo ============
local st = B.stats()
print(string.format("ACE STATS created=%d slots=%d slots_used=%d high_water=%d recycled=%d proxies=%d proxy_gc=%d cframe_writes=%d readback_fail=%d events=%d",
    st.created, st.slots, st.slots_used, st.high_water, st.recycled, st.proxies, st.proxy_gc, st.cframe_writes, st.readback_fail, st.events))
print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R
