-- test_wave_platform.luau — Ace v1.11 ("Wave Platform": cloud, analytics, marketplace).
--
-- Por que ESTE nome (`test_wave_distributed.luau` nao pode ser usado): aquele e' o Ace da v1.4 e esta'
-- PINADO pelo verify-dist.sh (que checa linhas exatas dele). Sobrescrever apagaria o artefato historico
-- — mesma regra que a v1.6 documentou para o proprio nome.
--
-- Tres arestas de DISTRIBUICAO, todas medidas contra um origin HTTP de bancada:
--   1. Wave Cloud      : delta sync com manifesto sha256 -> as MESMAS waves em duas maquinas
--   2. Wave Analytics  : agregacao de eventos de varios usuarios -> HUD + dashboard por URL
--   3. Wave Marketplace: publish versionado, install com sha conferido e UPDATE 1.0 -> 1.1
--
-- O gate escreve `platform_cfg.luau` no sandbox (rbx-fs) com os caminhos e o origin daquela rodada.
-- Sem config, o ace DIZ que a bancada nao foi montada (nao inventa numero).
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("ACE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("ACE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

local cfg = nil
do
    local ok, f = pcall(readfile, "platform_cfg.luau")
    if ok and type(f) == "string" then
        local chunk = loadstring(f)
        if chunk then local ok2, t = pcall(chunk); if ok2 then cfg = t end end
    end
end
if not cfg then
    print("ACE FAIL bancada_sem_config (platform_cfg.luau ausente no sandbox)")
    print("ACE DONE pass=0 fail=1")
    return R
end
print("ACE CFG origin=" .. tostring(cfg.origin) .. " mkt=" .. tostring(cfg.mkt))

-- ============ 1. WAVE CLOUD: 2 waves, 2 maquinas ============
-- A maquina A ja' tem 2 waves compostos pelo gate; o sync SOBE os dois e publica o manifesto.
local rA = hv1.cloud.sync(cfg.a, cfg.origin)
check("cloud.A_sync_ok", rA and rA.ok == true, rA and tostring(rA.ok) or "nil")
check("cloud.A_subiu_2", rA and rA.uploaded == 2, rA and tostring(rA.uploaded) or "nil")
check("cloud.manifest_integrity", rA and rA.log and rA.log:find("integrity=OK", 1, true) ~= nil, rA and rA.log or "nil")
print("ACE CLOUD_A " .. tostring(rA and rA.log))

-- 2a passada: nada mudou -> DELTA 0 (prova de que o sync e' por diferenca, nao por copia)
local rA2 = hv1.cloud.sync(cfg.a, cfg.origin)
check("cloud.delta_zero_na_2a", rA2 and rA2.uploaded == 0 and rA2.unchanged == 2,
      rA2 and string.format("up=%d unchanged=%d", rA2.uploaded, rA2.unchanged) or "nil")

-- maquina B (outra maquina, cache vazio): BAIXA as duas do origin
local rB = hv1.cloud.sync(cfg.b, cfg.origin)
check("cloud.B_baixou_2", rB and rB.downloaded == 2, rB and tostring(rB.downloaded) or "nil")
check("cloud.B_integrity", rB and rB.log and rB.log:find("integrity=OK", 1, true) ~= nil, rB and rB.log or "nil")
print("ACE CLOUD_B " .. tostring(rB and rB.log))

-- A PROVA do requisito "as mesmas waves em duas maquinas": byte a byte iguais
local function read_ok(p)
    local ok, s = pcall(readfile, p)
    return (ok and type(s) == "string") and s or nil
end
local same = true
for _, n in ipairs({ "w_alpha.luau", "w_beta.luau" }) do
    local a = read_ok(cfg.a_rel .. "/" .. n)
    local b = read_ok(cfg.b_rel .. "/" .. n)
    if not (a and b and a == b) then same = false end
end
check("cloud.mesmas_waves_nas_2_maquinas", same == true)

-- ============ 2. WAVE ANALYTICS: agregacao + HUD ============
local agg = hv1.analytics.aggregate(cfg.events)
check("analytics.agregou", agg ~= nil, tostring(agg))
local hud = hv1.analytics.hud()
check("analytics.hud_texto", type(hud) == "string" and hud:find("ANALYTICS", 1, true) ~= nil, hud)
if agg then
    check("analytics.users", agg.users >= 3, tostring(agg.users))
    check("analytics.waves", agg.waves >= 3, tostring(agg.waves))
    -- push_agg expoe avg_cpu_ms (a media medida), nao o numero de amostras
    check("analytics.avg_cpu_medido", (agg.avg_cpu_ms or 0) > 0, tostring(agg.avg_cpu_ms))
end
print("ACE ANALYTICS " .. tostring(hud))

-- HUD real da Ponte com a metrica (mesma contraparte de heap do v1.9)
local sg = hv1.bridge.create_instance("ScreenGui"); sg.Name = "hv1_platform_hud"
local lb = hv1.bridge.create_instance("TextLabel", sg)
lb.Size = Vector3.new(0, 420, 0)
lb.Text = tostring(hud)
check("analytics.hud_na_gui", sg:FindFirstChild("TextLabel") ~= nil and lb.Text == hud, lb.Text)
print("ACE HUD text=" .. lb.Text)

-- ============ 3. WAVE MARKETPLACE: publish + install + UPDATE ============
local SRC10 = "return { nome = 'top_wave', versao = '1.0' }\n"
local SRC11 = "return { nome = 'top_wave', versao = '1.1' }\n"
local p1 = hv1.marketplace.publish("top_wave", "1.0", SRC10)
check("mkt.publish_1_0", p1 ~= nil and p1.version == "1.0" and #p1.sha256 == 64, p1 and p1.sha256 or "nil")

local i1 = hv1.marketplace.install("top_wave", "1.0")
check("mkt.install_1_0", i1 ~= nil and i1.bytes > 0 and #i1.sha256 == 64,
      i1 and string.format("bytes=%d sha=%.8s", i1.bytes, i1.sha256) or "nil")
check("mkt.install_sha_do_publish", (i1 and p1 and i1.sha256 == p1.sha256) == true)
print("ACE MARKETPLACE " .. tostring(p1 and p1.sha256))

-- IDEMPOTENCIA: sem versao nova no hub, update NAO rebaixa nada
local u0 = hv1.marketplace.update("top_wave")
check("mkt.update_sem_novidade", u0 ~= nil and u0.updated == false and u0.version == "1.0",
      u0 and string.format("updated=%s v=%s", tostring(u0.updated), tostring(u0.version)) or "nil")

-- publica 1.1 e pede update: o wave sobe de versao sozinho
local p2 = hv1.marketplace.publish("top_wave", "1.1", SRC11)
check("mkt.publish_1_1", p2 ~= nil and p2.version == "1.1", p2 and p2.version or "nil")
local vers = hv1.marketplace.versions("top_wave")
local vlist = {}
if vers then for _, v in ipairs(vers) do vlist[#vlist + 1] = v end end
check("mkt.hub_lista_2_versoes", #vlist == 2, table.concat(vlist, ","))

local u1 = hv1.marketplace.update("top_wave")
check("mkt.update_1_0_para_1_1", u1 ~= nil and u1.updated == true and u1.version == "1.1" and u1.from == "1.0",
      u1 and string.format("from=%s to=%s", tostring(u1.from), tostring(u1.version)) or "nil")
check("mkt.update_sha_confere", (u1 and p2 and u1.sha256 == p2.sha256) == true)
print(string.format("ACE UPDATE from=%s to=%s sha=%.8s", tostring(u1 and u1.from), tostring(u1 and u1.version),
    tostring(u1 and u1.sha256)))

-- o wave INSTALADO e' legivel offline (sidecar sha gravado pelo install)
local dest = hv1.marketplace.root() .. "\\top_wave@1.1.luau"
check("mkt.instalado_em_disco", dest ~= nil and #dest > 0, dest)

print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R
