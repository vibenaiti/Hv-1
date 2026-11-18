-- test_wave_integrated.luau — Ace do hv-1 v1.5 ("Integração e Performance Nativa").
--
-- Três arestas, cada uma medida:
--   1. Native UI  : painel nativo (janela Win32/GDI) cria o wave por arrasto + dialogo de parametro
--   2. Wave API   : hv1.cloud.sync_async() — a sync roda em thread propria e o script CONTINUA
--   3. Marketplace: hv1.marketplace.publish(name, version) com versionamento e install verificado
--
-- Sai com "ACE DONE pass=N fail=M" (o gate lê esses números) e devolve R.
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("ACE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("ACE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

-- ============================ 1. NATIVE UI ============================
-- O painel cria o wave: janela real, arrasto pelos mesmos handlers do mouse, dialogo de parametro,
-- salvar. Aqui ele roda no modo determinista (sem depender de foco do desktop) e devolve o relatorio.
local pr = hv1.panel.script()
check("panel.ok", pr ~= nil and pr.ok == true, tostring(pr and pr.ok))
if pr then
    check("panel.nodes_renderizados", pr.nodes_drawn == 3, tostring(pr.nodes_drawn))
    check("panel.arestas_desenhadas", pr.edges_drawn == 2, tostring(pr.edges_drawn))
    check("panel.arrasto", pr.dragged == true and pr.drag_dx ~= 0,
          string.format("dx=%s", tostring(pr.drag_dx)))
    check("panel.edicao_parametro", pr.edited == true and pr.edit_to == 2.5,
          string.format("%s->%s", tostring(pr.edit_from), tostring(pr.edit_to)))
    check("panel.salvou", pr.saved == true, tostring(pr.save_path))
    check("panel.sem_imgui", pr.imgui == false, "gdi nativo")
    print(string.format("ACE PANEL nodes=%d edges=%d drag_dx=%s edit=%s->%s saved=%s",
        pr.nodes_drawn, pr.edges_drawn, tostring(pr.drag_dx), tostring(pr.edit_from), tostring(pr.edit_to), tostring(pr.saved)))

    -- O wave que o painel montou e' utilizavel: o mesmo grafo do editor vira JSON do composer e
    -- EXECUTA. (O readfile do caminho do painel nao serve: o sandbox do fs recusa caminho absoluto —
    -- politica do v1.0 — entao a ponte e' a propria API do editor, que e' o mesmo grafo.)
    local js = hv1.editor.to_composer_json()
    check("panel.wave_json", type(js) == "string" and #js > 100, type(js) == "string" and (#js .. " B") or "nil")
    if type(js) == "string" then
        local core, cerr = hv1.composer.load(js, "ui_wave")
        check("panel.wave_executa", core ~= nil, tostring(cerr))
        if core then
            check("panel.wave_primitivas", #core.primitives == 3, tostring(#core.primitives))
            -- o parametro editado no dialogo tem de chegar ao wave executavel
            local iv = core.primitives[2] and core.primitives[2].interval
            check("panel.wave_com_edicao", iv == 2.5, tostring(iv))
        end
    end
end

-- ============================ 2. WAVE API (assincrona) ============================
local ROOT = hv1.env("HV1_ACE_WAVES") or "C:/hv/ace_v15_waves"
local ORIGIN = hv1.env("HV1_CLOUD_ORIGIN") or "http://127.0.0.1:8796/"

local started, rc = hv1.cloud.sync_async(ROOT, ORIGIN)
check("cloud.async_iniciado", started == true and rc == 0, string.format("rc=%s", tostring(rc)))

-- o script CONTINUA rodando enquanto a sync acontece: contamos o trabalho feito durante a espera
local spins, saw_running, done = 0, false, false
local t0 = os.clock()
while os.clock() - t0 < 15 do
    spins += 1
    local st = hv1.cloud.status()
    if st.running then saw_running = true end
    if st.done then done = true; break end
    -- trabalho util enquanto a rede roda (prova de nao-bloqueio: o VM segue executando)
    local acc = 0
    for i = 1, 200 do acc += math.sqrt(i) end
end
check("cloud.assincrona_concluiu", done == true, tostring(done))
check("cloud.script_nao_bloqueou", spins > 1, string.format("%d voltas com trabalho durante a sync", spins))
local st = hv1.cloud.status()
print(string.format("ACE CLOUD_API sync completed, %d waves uploaded, %d downloaded (%d voltas)",
    st.uploaded, st.downloaded, spins))
check("cloud.log_presente", type(st.log) == "string" and st.log:find("CLOUD_SYNC", 1, true) ~= nil, tostring(st.log))

-- ============================ 3. MARKETPLACE (versionado) ============================
local MROOT = hv1.env("HV1_ACE_WAVES") or "C:/hv/ace_v15_waves"
local WNAME = hv1.env("HV1_ACE_WAVE_NAME") or "ace_wave"
local src = hv1.composer.from_json('{"name":"' .. WNAME .. '","primitives":[{"kind":"afk","interval":3,"action":"jump"}]}', WNAME)
local pub = hv1.marketplace.publish(WNAME, "1.0", src)
check("marketplace.publicou", pub ~= nil and pub.bytes > 0,
      pub and string.format("%s@%s %d B", pub.name, pub.version, pub.bytes))
local vers = hv1.marketplace.versions(WNAME)
check("marketplace.versoes", type(vers) == "table" and #vers >= 1, type(vers) == "table" and table.concat(vers, ",") or "nil")
local inst = hv1.marketplace.install(WNAME, "1.0")
check("marketplace.baixou", inst ~= nil and inst.bytes > 0, inst and (inst.path .. " " .. inst.bytes .. " B") or "nil")
print(string.format("ACE MARKETPLACE %s@1.0 published, versions=%s, install=%s B",
    WNAME, type(vers) == "table" and table.concat(vers, ",") or "-", inst and inst.bytes or 0))

print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R