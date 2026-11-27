-- test_wave_hardening_v16.luau — Ace do hv-1 v1.6 ("Hardening e Distribuição").
--
-- Por que este nome: `test_wave_distributed.luau` é o Ace da v1.4 e está PINADO pelo verify-dist.sh
-- (que checa linhas exatas dele). Sobrescrever apagaria o artefato histórico.
--
-- Três arestas, cada uma medida:
--   1. Auto-Update   : delta por chunk + integrity do arquivo montado antes do swap
--   2. Wave Debugger : breakpoint por node, pausa, inspeção de estado e retomada
--   3. Wave Docs     : help contextual da primitiva (params + exemplo + ajuda)
--
-- Sai com "ACE DONE pass=N fail=M" (o gate lê esses números) e devolve R.
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("ACE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("ACE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

-- ============================ 1. AUTO-UPDATE ============================
local ORIGIN = hv1.env("HV1_UPDATE_ORIGIN") or "http://127.0.0.1:8799/"
local up, uplog = hv1.update.check(ORIGIN, true)   -- dry-run: verifica sem escrever
check("update.check", up ~= nil, tostring(uplog))
if up then
    check("update.integrity_ok", tostring(uplog):find("integrity=OK", 1, true) ~= nil, tostring(uplog))
    check("update.delta_menor_que_o_binario", up.delta_bytes > 0 and up.delta_bytes < up.total_size,
          string.format("delta=%d B de %d B", up.delta_bytes, up.total_size))
    check("update.nao_escreveu_no_check", up.written == false, "dry-run: nada staged")
    check("update.versao_alvo", up.version ~= "" and up.version ~= nil, tostring(up.version))
    print(string.format("ACE UPDATE %s delta=%dB chunks=%d/%d staged=%s",
        up.version, up.delta_bytes, up.chunks_changed, up.chunks_total, tostring(up.staged_path)))
end
local pend, staged = hv1.update.pending()
check("update.pending_consultavel", type(pend) == "boolean", tostring(staged))

-- ============================ 2. WAVE DEBUGGER ============================
hv1.telemetry.reset()
hv1.wavedbg.reset()
local WJSON = '{"name":"dbg_wave","primitives":[{"kind":"teleport","target":[0,100,0],"lock":true},{"kind":"afk","interval":5,"action":"jump"}]}'
local core, cerr = hv1.composer.load(WJSON, "dbg_wave")
check("debugger.wave_carregado", core ~= nil, tostring(cerr))

local nbp = hv1.wavedbg.breakpoint("teleport")
check("debugger.breakpoint_armado", nbp >= 1, tostring(nbp))
if core then
    core:tick(0.016)
    check("debugger.pausou_no_node", hv1.wavedbg.paused() == true, tostring(hv1.wavedbg.paused()))
    check("debugger.node_pausado", hv1.wavedbg.paused_kind() == "teleport", tostring(hv1.wavedbg.paused_kind()))
    local st = hv1.wavedbg.state()
    check("debugger.estado_inspecionavel", type(st) == "string" and st:find("x=0", 1, true) ~= nil and st:find("y=100", 1, true) ~= nil,
          tostring(st))
    print(string.format("ACE DEBUGGER paused at node '%s', state=%s", tostring(hv1.wavedbg.paused_kind()), tostring(st)))
    -- o node pausado NAO executou (telemetria prova: 0 teleports)
    local t0 = hv1.telemetry.report().teleport or 0
    check("debugger.node_nao_executou", t0 == 0, tostring(t0))
    hv1.wavedbg.resume()
    core:tick(0.016)
    local t1 = hv1.telemetry.report().teleport or 0
    check("debugger.retomou_e_executou", hv1.wavedbg.paused() == false and t1 == 1,
          string.format("paused=%s teleport=%d", tostring(hv1.wavedbg.paused()), t1))
end

-- ============================ 3. WAVE DOCS ============================
local line, params, example, help = hv1.docs.for_node("afk")
check("docs.linha_contrato", line == "DOCS_OK: afk primitive, params={interval, action}, example={\"kind\":\"afk\",\"interval\":5,\"action\":\"jump\"}",
      tostring(line))
check("docs.params", params == "interval, action", tostring(params))
check("docs.exemplo", type(example) == "string" and example:find("\"kind\":\"afk\"", 1, true) ~= nil, tostring(example))
check("docs.ajuda", type(help) == "string" and #help > 20, tostring(help))
local all = hv1.docs.all()
check("docs.todas_as_primitivas", type(all) == "table" and #all == 3, type(all) == "table" and table.concat(all, ",") or "nil")
local tip = hv1.docs.tooltip("afk")
check("docs.tooltip_multilinha", type(tip) == "string" and tip:find("\n") ~= nil, type(tip) == "string" and tostring(#tip .. " B") or "nil")
print("ACE DOCS " .. tostring(line))

print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R