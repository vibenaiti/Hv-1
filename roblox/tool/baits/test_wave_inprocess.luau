-- test_wave_inprocess.luau — Ace v1.9 ("Ponte de Execucao In-Process").
--
-- Exercita as quatro arestas da Ponte sobre o runtime vivo, nas duas posturas possiveis:
--
--   (a) CLIENTE ACOPLADO (mo-rbx-host.exe --attach <pid>): o alvo e' o processo hospedeiro do jogo.
--       O Service Router resolve `Players` no DataModel DELE, o CFrame e' escrito na memoria DELE com
--       readback, e o Event Bus traduz um jogador novo que aparece na arvore DELE.
--   (b) SEM CLIENTE (canal nulo / menu): as mesmas quatro arestas rodam sobre o HEAP DESTE processo
--       (o slot da Ponte), que e' a unica contraparte possivel sem canal. O ace diz em qual modo esta'
--       (ACE MODE live=...) — nao disfarca um modo de outro.
--
-- Sai com "ACE DONE pass=N fail=M" (o gate le' esses numeros) e devolve R.
local R = { pass = 0, fail = 0 }
local function check(name, cond, detail)
    if cond then R.pass = R.pass + 1; print(string.format("ACE PASS %s%s", name, detail and (" (" .. detail .. ")") or ""))
    else R.fail = R.fail + 1; print(string.format("ACE FAIL %s%s", name, detail and (" (" .. detail .. ")") or "")) end
    return cond
end

if not (hv1 and hv1.bridge) then
    print("ACE FAIL bridge_ausente")
    print("ACE DONE pass=0 fail=1")
    return R
end
local B = hv1.bridge

-- ============ 1. INSTANCE FACTORY (heap do hospedeiro) ============
-- install_factory() e' OPT-IN: o global Instance.new so' e' sequestrado quando o operador pede. A
-- porta de falha nomeada do v1.8 continua sendo o padrao (o gate do v1.8 assere exatamente isso).
local st0 = B.stats()
local installed = B.install_factory()
check("factory.instalado", installed == true)

local sg = Instance.new("ScreenGui")
check("factory.screengui", sg ~= nil and sg.ClassName == "ScreenGui", tostring(sg))
check("factory.proxy_tem_ref", tostring(sg):find("0x") ~= nil, tostring(sg))

-- "Nenhum objeto na VM sem contraparte no heap": cada create aloca um slot ANTES de devolver o proxy.
local st1 = B.stats()
check("factory.slot_por_objeto", st1.created == st1.slots and st1.created >= st0.created + 1,
      string.format("created=%d slots=%d", st1.created, st1.slots))

-- propriedade: escrita de memoria + leitura de volta (nao um campo Lua paralelo)
sg.Enabled = false
check("factory.enabled_roundtrip", sg.Enabled == false, tostring(sg.Enabled))
sg.Enabled = true
check("factory.enabled_roundtrip_on", sg.Enabled == true)

-- classe invalida = falha nomeada, nao objeto fantasma
local bad, berr = B.create_instance("")
check("factory.classe_invalida_nomeada", bad == nil and type(berr) == "string" and #berr > 0, tostring(berr))

-- ============ 2. SERVICE ROUTER ============
local players = B.get_service("Players")
check("service.players", players ~= nil, tostring(players))
check("service.players_classe", players ~= nil and players.ClassName == "Players", tostring(players and players.ClassName))
local players_again = B.get_service("Players")
check("service.cache_hit", B.stats().cache_hits >= 1, tostring(B.stats().cache_hits))

-- ============ 3. LocalPlayer + HumanoidRootPart ============
-- caminho vivo: Players.LocalPlayer da arvore do hospedeiro do jogo
local lp = players and players.LocalPlayer
local hrp = nil
local mode = "host"
if lp then
    local ch = lp.Character
    hrp = ch and ch:FindFirstChild("HumanoidRootPart")
    if hrp then mode = "live" end
end

-- sem cliente (ou sem personagem montado): a Ponte monta a hierarquia no heap DESTE processo, para o
-- resto do ace exercitar as mesmas arestas. E' contraparte real (slot), nao um stub Lua.
if not hrp then
    if not lp then
        lp = B.create_instance("Player", players)
        lp.Name = "hv1_localplayer"
    end
    local chr = B.create_instance("Model", lp)
    chr.Name = "Character"
    hrp = B.create_instance("Part", chr)
    hrp.Name = "HumanoidRootPart"
end
check("player.localplayer_resolvido", lp ~= nil, tostring(lp))
check("player.hrp", hrp ~= nil and hrp.Name == "HumanoidRootPart", tostring(hrp))

-- ============ 4. CFrame BRIDGE (lock + teleporte) ============
B.bind_target(hrp)                                           -- alvo do lock: cliente ou slot do host
local ok_place = B.set_cframe(hrp, 50, 5, 50)               -- desvia, para o lock ter o que corrigir
check("cframe.escrita_inicial", ok_place == true, tostring(ok_place))

B.set_target(0, 100, 0)
B.lock(true)
local w0 = B.stats().cframe_writes
local acts = B.pump()                                        -- um passo do lock
check("cframe.lock_corrigiu", B.stats().cframe_writes > w0, string.format("acts=%d writes=%d", acts, B.stats().cframe_writes))

local cf = B.get_cframe(hrp)
local pos_ok = cf ~= nil and math.abs(cf.X - 0) < 0.01 and math.abs(cf.Y - 100) < 0.01 and math.abs(cf.Z - 0) < 0.01
check("cframe.confere_alvo", pos_ok, tostring(cf))
check("cframe.write_ok_sem_falha", B.stats().readback_fail == 0, tostring(B.stats().readback_fail))

-- ============ 5. GUI REAL mostrando a posicao ============
local pg = nil
if mode == "live" and lp then pg = lp:FindFirstChild("PlayerGui") end
local lb = B.create_instance("TextLabel")
check("gui.criado_sem_pai", lb ~= nil and lb.Parent == nil)
lb.Parent = sg                                             -- escrita de Parent = INSTANCE_REPARENTED
check("gui.parent_escrito", lb.Parent ~= nil)
lb.Size = Vector3.new(0, 320, 0)
lb.Text = string.format("hv1 pos %.1f %.1f %.1f  [%s]", cf and cf.X or -1, cf and cf.Y or -1, cf and cf.Z or -1, mode)
check("gui.label_filho", sg:FindFirstChild("TextLabel") ~= nil)
check("gui.texto_com_posicao", lb.Text:find("100") ~= nil, lb.Text)
check("gui.nome_completo", lb:GetFullName() == "ScreenGui.TextLabel", lb:GetFullName())
if mode == "live" and pg then
    print("ACE GUI parent=PlayerGui (cliente)")
else
    print("ACE GUI parent=heap-do-host (sem canal)")
end
print("ACE GUI text=" .. lb.Text)

-- ============ 6. EVENT BUS (PlayerAdded) ============
local got = 0
local joined = nil
local ok_on = B.on("PlayerAdded", function(p) got = got + 1; joined = p end)
check("event.handler_registrado", ok_on == true)

local evmode = "synthetic"
if mode == "live" then
    -- o alvo de bancada acrescenta um jogador DEPOIS do start: o pump espera por ele. O valor e' um
    -- TETO (volta assim que o evento chega), nao um sleep. 25 s cobre a folga de start do host.
    -- (os.getenv nao existe neste Luau: a espera e' fixa no ace e o gate apenas garante a janela.)
    local wait_ms = 25000
    B.pump()                                  -- 1o passo: marca os jogadores JA' presentes
    local acts_ev = B.pump(wait_ms)            -- espera um jogador NOVO na arvore do hospedeiro
    if got > 0 then evmode = "live" end
end
if got == 0 then                              -- sem canal (ou sem jogador novo): dispara o sinal
    B.fire("PlayerAdded", lp)
end
check("event.handler_invocado", got >= 1, "got=" .. tostring(got))
check("event.payload_recebido", joined ~= nil, tostring(joined))
print(string.format("ACE EVENT got=%d mode=%s payload=%s", got, evmode, tostring(joined)))
print(string.format("ACE MODE live=%s hrp=%s", tostring(mode == "live"), tostring(hrp)))

-- ============ 7. Laudo ============
local st = B.stats()
print(string.format("ACE STATS created=%d slots=%d services=%d cache=%d writes=%d readback_fail=%d events=%d handlers=%d",
    st.created, st.slots, st.services, st.cache_hits, st.cframe_writes, st.readback_fail, st.events, st.handlers))
print(string.format("ACE DONE pass=%d fail=%d", R.pass, R.fail))
return R
