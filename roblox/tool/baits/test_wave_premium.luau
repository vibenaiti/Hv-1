-- test_wave_premium.luau — Ace do hv-1 v1.1 ("Wave IDE").
--
-- Exercita as tres arestas do relatorio v1.1:
--   1. Script Debugger  : erro de script mapeado para a LINHA do fonte, via hook de pcall/xpcall
--   2. Mirror           : posicao de TODOS os jogadores (contexto replicado, nao servidor — ver doc)
--   3. Wave Hub         : require("hv1://marketplace/<nome>") com download + cache local
--
-- Sai com ACE pass=N fail=M no stdout (o verificador le esses numeros) e devolve a tabela R.
local R = { pass = 0, fail = 0, notes = {} }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("ACE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("ACE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

-- =========================== 1. SCRIPT DEBUGGER ===========================
-- O probe abaixo tem o erro na LINHA 15 do proprio fonte (contingencia: o teste exige linha 15,
-- entao a linha e' dado do teste, nao do numero de linhas deste arquivo).
local PROBE = table.concat({
    "-- ace probe: erro na linha 15",
    "local _1 = 1",
    "local _2 = 2",
    "local _3 = 3",
    "local _4 = 4",
    "local _5 = 5",
    "local _6 = 6",
    "local _7 = 7",
    "local _8 = 8",
    "local _9 = 9",
    "local _10 = 10",
    "local _11 = 11",
    "local _12 = 12",
    "local obj = nil",
    "local v = obj.CFrame",
    "return v",
}, "\n")

hv1.debugger.clear()
local ok_t, err_t = hv1.debugger.trace(PROBE, "ace/probe.luau")
local e = hv1.debugger.last()
check("debugger.trace_falhou", ok_t == false, tostring(err_t))
check("debugger.line_15", e ~= nil and e.line == 15, e and ("line=" .. tostring(e.line)) or "sem registro")
check("debugger.mapped_fonte", e ~= nil and e.mapped == true, e and tostring(e.source_line) or "-")
check("debugger.texto_script_error", e ~= nil and string.find(e.text or "", "^SCRIPT_ERROR: line 15: ") ~= nil,
      e and e.text or "-")

-- hook de pcall: intercepta sem mudar a semantica
local n0 = hv1.debugger.count()
local ok_p, err_p = pcall(function() local x = nil; return x.CFrame end)
local n1 = hv1.debugger.count()
check("pcall.devolve_false", ok_p == false, tostring(err_p))
check("pcall.interceptado", n1 == n0 + 1, string.format("%d -> %d", n0, n1))
check("pcall.erro_preservado", type(err_p) == "string" and string.find(err_p, "CFrame") ~= nil, tostring(err_p))

-- pcall com multiplos resultados e com sucesso nao pode ser afetado pelo hook
local a, b, c = pcall(function() return 1, 2, 3 end)
check("pcall.multiret", a == true and b == 1 and c == 2 and select("#", pcall(function() return 1, 2, 3 end)) == 4,
      string.format("%s %s %s n=%d", tostring(a), tostring(b), tostring(c),
                    select("#", pcall(function() return 1, 2, 3 end))))
local sx, vx = xpcall(function() return "v" end, function(x) return x end)
check("xpcall.sucesso", sx == true and vx == "v", string.format("%s %s", tostring(sx), tostring(vx)))

-- prova de que a linha vem do BYTECODE (debugLevel=1) e nao de heuristica de texto
local mt = hv1.debugger.maptest(PROBE, "ace/maptest.luau")
check("maptest.debugLevel1", mt.with_debug == 15, tostring(mt.with_debug))
check("maptest.debugLevel0_sem_linha", mt.without_debug == 0, tostring(mt.without_debug))

-- ======================= 2. MIRROR (contexto replicado) =======================
-- Imprime GHOST_CTX / GHOST_PLAYER por jogador. source=replicated-client: o executor roda no
-- cliente; ver roblox/docs/WAVE-IDE-v1.1.md §2 para a refutacao do "ghost no servidor".
local okg, ghost = pcall(require, "hv1://marketplace/ghost")
if check("ghost.require", okg, tostring(ghost)) then
    local snap = ghost.log()            -- emite as linhas GHOST_* lidas pelo verificador
    if snap.blocked then
        check("ghost.jogadores", false, snap.blocked)
        check("ghost.todos_com_posicao", false, snap.blocked)
        check("ghost.nao_so_local", false, snap.blocked)
        check("ghost.nao_autoritativo", snap.authoritative == false, tostring(snap.authoritative))
    else
        check("ghost.tem_jogadores", snap.count > 0, "count=" .. tostring(snap.count))
        check("ghost.todos_com_posicao", snap.with_position == snap.count,
              string.format("%d/%d", snap.with_position, snap.count))
        check("ghost.nao_so_local", snap.count > 1, "players=" .. tostring(snap.count))
        check("ghost.nao_autoritativo", snap.authoritative == false, tostring(snap.authoritative))
    end
end

-- =========================== 3. WAVE HUB / MARKETPLACE ===========================
local okw, waves = pcall(require, "hv1://marketplace/top_waves")
if check("market.require", okw, tostring(waves)) then
    check("market.modulo_id", waves.name == "top_waves", tostring(waves.name))
    check("market.waves_publicadas", waves.count() == 3, tostring(waves.count()))
    print("ACE " .. waves.run(1))
    print("ACE " .. waves.run(2))
    local st = hv1.marketplace.status()
    check("market.cache_em_disco", st.bytes > 0, string.format("%d B em %s", st.bytes, tostring(st.path)))
    check("market.sha256_publicado", type(st.sha256) == "string" and #st.sha256 == 64, tostring(st.sha256))
    -- segunda chamada: mesmo valor, sem rede (cache de VM)
    local waves2 = require("hv1://marketplace/top_waves")
    local st2 = hv1.marketplace.status()
    check("market.carga_unica", waves2 == waves and st2.network == false, tostring(st2.network))
end

print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R