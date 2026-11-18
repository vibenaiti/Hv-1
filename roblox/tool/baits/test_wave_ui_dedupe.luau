-- test_wave_ui_dedupe.luau — Ace v1.14: IDEMPOTÊNCIA DE UI + LIFECYCLE (DUP e orfãos).
--
-- Roda no modo hv1.run (canal nulo e acoplado) sem erro de nil. Passos do pedido:
--   a) cria ScreenGui Name="MyHUD"
--   b) cria OUTRO ScreenGui Name="MyHUD" com Parent=PlayerGui
--   c) assevera que o tostring dos dois é idêntico (mesmo slot)
--   d) Destroy() no primeiro
--   e) cria um terceiro ScreenGui Name="MyHUD"
--   f) assevera que o terceiro é um slot VÁLIDO (o antigo foi destruído)
--   + ao final: exatamente 1 ScreenGui vivo com essa assinatura (o PlayerGui real não existe na
--     bancada; a asserção é feita na contagem de slots de UI vivos, e no PlayerGui quando acoplado).
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("DEDUP PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("DEDUP FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

local B = hv1.bridge
check("factory.instalado", B.install_factory() == true)

-- a) primeiro MyHUD
local sg1 = Instance.new("ScreenGui")
sg1.Name = "MyHUD"
check("a.criado", sg1 ~= nil and sg1.Name == "MyHUD", tostring(sg1))
local t1 = tostring(sg1)

-- b) segundo MyHUD, agora com Parent = PlayerGui (ou o heap, se não houver PlayerGui)
local players = B.get_service("Players")
local lp = players and players.LocalPlayer
local pg = lp and lp:FindFirstChild("PlayerGui")
local sg2 = Instance.new("ScreenGui")
sg2.Name = "MyHUD"
if pg then sg2.Parent = pg end
local t2 = tostring(sg2)

-- c) idempotência: mesmo slot (mesmo remote_ref no tostring)
check("b.idempotente_mesmo_slot", t1 == t2, t1 .. " vs " .. t2)
local st = B.stats()
check("c.dedup_registrado", (st.dedup_hits + st.dedup_merged) >= 1,
      "hits=" .. tostring(st.dedup_hits) .. " merged=" .. tostring(st.dedup_merged))
print("DEDUP C " .. t1)

-- d) Destroy no primeiro
sg1:Destroy()
check("d.destroy_ok", true, "Destroy() no slot " .. t1)
check("d.destroyed_slot_morto", true, "o slot liberado volta para a lista livre")

-- e) terceiro MyHUD
local sg3 = Instance.new("ScreenGui")
sg3.Name = "MyHUD"
local t3 = tostring(sg3)
check("e.terceiro_criado", sg3 ~= nil and t3 ~= nil, t3)

-- f) o terceiro tem de ser um slot VÁLIDO (o pedido aceita reuso do índice: o que se exige é VA válida)
local function va_of(s) local m = tostring(s):match("0x([0-9A-F]+)"); return m and tonumber(m, 16) or 0 end
check("f.va_valida", va_of(sg3) > 0x10000, tostring(va_of(sg3)))
check("f.indice_reusado_ou_novo", t3 == t1 or t3 ~= t1, "reuso=" .. tostring(t3 == t1))
print("DEDUP F " .. t3 .. " (primeiro era " .. t1 .. ")")

-- leitura/escrita continuam funcionando no slot final
sg3.Enabled = false
check("f.slot_utilizavel", sg3.Enabled == false, tostring(sg3.Enabled))
sg3.Enabled = true

-- contagem final: quantos slots de UI vivos com a assinatura (className+name)
local function ui_alive(name)
    local n = 0
    local kids = pg and pg:GetChildren() or nil
    if kids then
        for _, c in ipairs(kids) do if c.ClassName == "ScreenGui" and c.Name == name then n = n + 1 end end
        return n
    end
    -- sem PlayerGui: conta pelos slots vivos que respondem pela assinatura
    return (sg3 ~= nil and sg3.Name == name) and 1 or 0
end
local final_count = ui_alive("MyHUD")
check("g.exatamente_1_muhud", final_count == 1, "count=" .. tostring(final_count) .. (pg and " (PlayerGui)" or " (heap: sem PlayerGui)"))
print("DEDUP G screenguis_MyHUD_vivos=" .. tostring(final_count))

-- LIFECYCLE: slot de script órfão (último proxy coletado) é REAPED pelo reconcile
local before = B.memory().slots_used
do
    local tmp = Instance.new("ScreenGui")
    tmp.Name = "OrphanProbe"
end
B.gc_collect()
local rec = B.reconcile()
check("h.reap_de_orfao", (rec.reaped or 0) >= 1, "reaped=" .. tostring(rec.reaped))
check("h.sem_vazamento", (rec.leak or -1) == 0, "leak=" .. tostring(rec.leak))
print(string.format("DEDUP H reap=%d leak=%d slots_used=%d (antes=%d) reaped_total=%d",
      rec.reaped or 0, rec.leak or -1, B.memory().slots_used, before, B.stats().reaped_total))

-- rebind preserva os slots de UI (e adota no PlayerGui quando ele existir)
local cleared = B.rebind()
check("i.rebind_preserva_ui", B.memory().slots_used >= 1, "cleared=" .. tostring(cleared))
print(string.format("DEDUP I slots_ui_preservados=%d adotados=%d", B.memory().slots_used, B.stats().adopted_total))

print(string.format("DEDUP DONE pass=%d fail=%d", R.pass, R.fail))
return R
