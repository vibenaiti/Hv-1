-- v155_client.lua — v1.55 harness v2 (estado vivo). label=owner
-- Mede o DELTA no PlayerGui (com settle), a linha do tempo do estado (para ler os cliques) e a camera.
local RS = game:GetService("ReplicatedStorage")
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local CoreGui = game:GetService("CoreGui")
local lp = Players.LocalPlayer
local pg = lp and lp:FindFirstChild("PlayerGui")

local function gui_nodes() return pg and #pg:GetDescendants() or -1 end
local function highlights()
	local n = 0
	for _, m in ipairs(workspace:GetChildren()) do
		if m:IsA("Model") and m:FindFirstChild("GloryHighlight") then n = n + 1 end
	end
	return n
end
local function coregui_names()
	local okc, res = pcall(function()
		local t = {}
		for _, c in ipairs(CoreGui:GetChildren()) do t[#t + 1] = c.ClassName .. ":" .. c.Name end
		table.sort(t)
		return table.concat(t, ",")
	end)
	if okc then return res end
	return "ERRO_ACCESSAO:" .. tostring(res):sub(1, 120)
end
local function find_ui()
	local root
	if pg then
		for _, c in ipairs(pg:GetChildren()) do
			if c:IsA("ScreenGui") and c:FindFirstChild("MainWindow", true) then root = c end
		end
	end
	if not root then
		local okc, cg = pcall(function() return CoreGui:FindFirstChild("Glorybound_Refined_UI") end)
		if okc and cg then root = cg end
	end
	if not root then return nil end
	local mw = root:FindFirstChild("MainWindow", true)
	local side = mw and mw:FindFirstChild("Sidebar", true)
	local cont = mw and mw:FindFirstChild("ContentContainer", true)
	local sw
	if cont then
		for _, f in ipairs(cont:GetDescendants()) do
			if f:IsA("Frame") then
				local lb = f:FindFirstChildOfClass("TextLabel")
				if lb and lb.Text == "ESP" then sw = f:FindFirstChild("switch") end
			end
		end
	end
	local tog = mw and mw:FindFirstChild("ToggleUI", true)
	return { root = root, mw = mw, side = side, cont = cont, esp_switch = sw, toggle = tog }
end
local function ui_state()
	local u = find_ui()
	if not u then return nil end
	local s = u.esp_switch
	local active, visiveis = "?", 0
	if u.cont then
		for _, c in ipairs(u.cont:GetChildren()) do
			if c:IsA("GuiObject") and c.Visible then
				visiveis = visiveis + 1
				active = string.gsub(c.Name, "_Content$", "")
			end
		end
	end
	local tabs = {}
	if u.side then
		for _, c in ipairs(u.side:GetChildren()) do
			if c:IsA("TextButton") then
				tabs[#tabs + 1] = (c.Text or c.Name) .. "@" .. string.format("%d,%d|%dx%d",
					c.AbsolutePosition.X, c.AbsolutePosition.Y, c.AbsoluteSize.X, c.AbsoluteSize.Y)
			end
		end
	end
	return {
		active_tab = active,
		tabs_visiveis = visiveis,
		sidebar_botoes = table.concat(tabs, " "),
		window_visible = u.mw and u.mw.Visible or nil,
		sidebar_visible = u.side and u.side.Visible or nil,
		content_visible = u.cont and u.cont.Visible or nil,
		window_size = u.mw and tostring(math.floor(u.mw.AbsoluteSize.X)) .. "x" .. tostring(math.floor(u.mw.AbsoluteSize.Y)) or nil,
		toggle_text = u.toggle and u.toggle.Text or nil,
		esp_switch = s and string.format("%d,%d,%d", s.BackgroundColor3.R * 255, s.BackgroundColor3.G * 255, s.BackgroundColor3.B * 255) or nil,
		esp_pos = s and string.format("%d,%d|%dx%d", s.AbsolutePosition.X, s.AbsolutePosition.Y, s.AbsoluteSize.X, s.AbsoluteSize.Y) or nil,
		toggle_pos = u.toggle and string.format("%d,%d|%dx%d", u.toggle.AbsolutePosition.X, u.toggle.AbsolutePosition.Y, u.toggle.AbsoluteSize.X, u.toggle.AbsoluteSize.Y) or nil,
	}
end

-- 1) settle do lugar
local settle_ms = 0
if pg then
	local prev, stable = gui_nodes(), 0
	while settle_ms < 20000 and stable < 2 do
		task.wait(0.5)
		settle_ms = settle_ms + 500
		local cur = gui_nodes()
		if cur == prev then stable = stable + 1 else stable = 0 end
		prev = cur
	end
end

local n_before = gui_nodes()
local h_before = highlights()
local before = {}
if pg then for _, d in ipairs(pg:GetDescendants()) do before[d] = true end end
local sib = nil
if script and script.Parent then sib = script.Parent:FindFirstChild("script") end

-- 2) amostrador paralelo (roda durante e depois do corpo: e' ele que le os cliques)
local samples = {}
_G.HV555 = { label = "owner", samples = samples, report = nil }
local stop = false
task.spawn(function()
	local n = 0
	while not stop and n < 900 do
		local st = ui_state() or {}
		local e = {}
		for k, v in pairs(st) do e[k] = v end
		e.t = math.floor(os.clock() * 1000)
		e.nodes = gui_nodes()
		e.hl = highlights()
		samples[#samples + 1] = e
		n = n + 1
		task.wait(0.2)
	end
end)

-- 3) corpo
local t0 = os.clock()
local ok, ret = pcall(function()
-- 🔥 Definição do Tipo Expandida para incluir as funções obrigatórias
local __DARKLUA_BUNDLE_MODULES={cache={}}do do local function __modImpl()--!strict





































local RunService = game:GetService("RunService")
local Players = game:GetService("Players")













local LocalPlayer = Players.LocalPlayer

-- Inicialização vazia das funções para satisfazer o contrato do tipo estrito
local Farm= {
	Active = false,
	BehindEnemy = false,
	Velocity = 50,
	Connection = nil,
	Toggle = nil ,
	ToggleBehindPosition = nil ,
	SetVelocity = nil ,
	Unload = nil 
}

local function getTargetMonster()	
local workspaceEnemies = workspace:FindFirstChild("Enemies") or workspace:FindFirstChild("Monsters")
	if not workspaceEnemies then return nil end
	
	local closest= nil
	local shortestDistance = math.huge
	local character = LocalPlayer.Character
	if not character or not character:FindFirstChild("HumanoidRootPart") then return nil end
	local hrp = character.HumanoidRootPart 	
	
for _, child in ipairs(workspaceEnemies:GetChildren()) do
		if child:IsA("Model") and child:FindFirstChild("HumanoidRootPart") and child:FindFirstChildOfClass("Humanoid") then
			local hum = (child:FindFirstChildOfClass("Humanoid") )			
if hum.Health > 0 then
				local enemyHrp = child.HumanoidRootPart 				
local dist = (hrp.Position - enemyHrp.Position).Magnitude
				if dist < shortestDistance then
					shortestDistance = dist
					closest = child
				end
			end
		end
	end
	return closest
end

local function stepPhysicalMovement(dt)
	if not Farm.Active then return end
	local character = LocalPlayer.Character
	if not character then return end
	
	local humanoid = character:FindFirstChildOfClass("Humanoid")
	local hrp = (character:FindFirstChild("HumanoidRootPart") )	
	
if humanoid and hrp then
		humanoid.PlatformStand = true
		
		local target = getTargetMonster()
		if target then
			local validTarget = target 			
local targetHrp = (validTarget:FindFirstChild("HumanoidRootPart") )			
			
if targetHrp then
				local targetPos = targetHrp.Position
				
				if Farm.BehindEnemy then
					targetPos = targetPos - (targetHrp.CFrame.LookVector * 3.5) + Vector3.new(0, 1.5, 0)
				end
				
				local direction = (targetPos - hrp.Position)
				local distance = direction.Magnitude
				
				if distance > 2 then
					hrp.AssemblyLinearVelocity = direction.Unit * Farm.Velocity
				else
					hrp.AssemblyLinearVelocity = Vector3.new(0, 0, 0)
				end
				
				hrp.CFrame = CFrame.new(hrp.Position, Vector3.new(targetHrp.Position.X, hrp.Position.Y, targetHrp.Position.Z))
			else
				hrp.AssemblyLinearVelocity = Vector3.new(0, 0, 0)
			end
		else
			hrp.AssemblyLinearVelocity = Vector3.new(0, 0, 0)
		end
	end
end

-- 🔥 Atribuição direta respeitando a forma original da tabela declarada
function Farm.Toggle(value)	
Farm.Active = value
	if value then
		if not Farm.Connection then
			Farm.Connection = RunService.Heartbeat:Connect(stepPhysicalMovement)
		end
	else
		local character = LocalPlayer.Character
		if character then
			local humanoid = character:FindFirstChildOfClass("Humanoid")
			if humanoid then humanoid.PlatformStand = false end
			local hrp = (character:FindFirstChild("HumanoidRootPart") )			
if hrp then hrp.AssemblyLinearVelocity = Vector3.new(0, 0, 0) end
		end
	end
end

function Farm.ToggleBehindPosition(value)	
Farm.BehindEnemy = value
end

function Farm.SetVelocity(value)	
Farm.Velocity = value
end

function Farm.Unload()	
Farm.Toggle(false)
	if Farm.Connection then
		Farm.Connection:Disconnect()
		Farm.Connection = nil
	end
end

return Farm
end function __DARKLUA_BUNDLE_MODULES.a()local v=__DARKLUA_BUNDLE_MODULES.cache.a if not v then v={c=__modImpl()}__DARKLUA_BUNDLE_MODULES.cache.a=v end return v.c end end do local function __modImpl()--!strict

local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Network = {}

-- Armazena dinamicamente o controle de remotes de ataque encontrados





local cachedAttackRemote= nil

-- Scanner agressivo para localizar o canal de registro de dano no Glorybound
local function findAttackRemote()	
if cachedAttackRemote then 
		return cachedAttackRemote 
	end

	-- Busca por padrões comuns de nomenclaturas de combate do ecossistema do jogo
	for _, instance in ipairs(ReplicatedStorage:GetDescendants()) do
		if instance:IsA("RemoteEvent") then
			local name = instance.Name:lower()
			if name:find("attack") or name:find("hit") or name:find("swing") or name:find("combat") or name:find("strike") then
				cachedAttackRemote = instance
				return instance
			end
		end
	end
	return nil
end

-- Força o registro de dano combinando ativação física com bypass de validação de rede
function Network.sendCombatStrike(tool, target)
	-- Passo 1: Simulação Legítima de Entrada Física
	tool:Activate()

	-- Passo 2: Fire direto no Remote de Combate (Se mapeado pelo scanner)
	local attackRemote = findAttackRemote()
	if attackRemote then
		-- Payloads comuns do ecossistema Glorybound (Alvo, Posição ou Tool)
		attackRemote:FireServer(target.Humanoid, target.RootPart.CFrame)
		attackRemote:FireServer(target.RootPart)
		attackRemote:FireServer("Hit", target.RootPart)
	end
end

return Network
end function __DARKLUA_BUNDLE_MODULES.b()local v=__DARKLUA_BUNDLE_MODULES.cache.b if not v then v={c=__modImpl()}__DARKLUA_BUNDLE_MODULES.cache.b=v end return v.c end end do local function __modImpl()--!strict
-- Caminho: src/debug.luau


local LogService = game:GetService("LogService")
local TestService = game:GetService("TestService")

local Logger = {}



function Logger.log(level, message)
	local timestamp = os.date("%X")
	local formattedMessage = string.format("[%s] [%s] %s", timestamp, level, message)
	
	-- Usa estritamente o output padrão de forma controlada para evitar estouro de buffer no Wave
	if level == "ERROR" then
		TestService:Message(formattedMessage)
	else
		print(formattedMessage)
	end
end

-- Interceptor global de segurança para capturar as falhas remanescentes do main.luau
local function startGlobalErrorInterceptor()
	LogService.MessageOut:Connect(function(message, messageType)
		if messageType == Enum.MessageType.MessageError then
			-- Filtra mensagens do console para capturar erros de membros inválidos do loader
			if message:find("XAlignment") or message:find("YAlignment") or message:find("member") then
				Logger.log("ERROR", "💥 FALHA DE PROPRIEDADE DETECTADA: " .. message)
			end
		end
	end)
end

startGlobalErrorInterceptor()

return Logger
end function __DARKLUA_BUNDLE_MODULES.c()local v=__DARKLUA_BUNDLE_MODULES.cache.c if not v then v={c=__modImpl()}__DARKLUA_BUNDLE_MODULES.cache.c=v end return v.c end end do local function __modImpl()--!strict

local Players = game:GetService("Players")
local Network = __DARKLUA_BUNDLE_MODULES.b()
local Logger = __DARKLUA_BUNDLE_MODULES.c()








local LocalPlayer = Players.LocalPlayer
local Combat= {
	KillAuraActive = false,
	Connection = nil,
	ToggleKillAura = nil ,
	Unload = nil 
}

function Combat.ToggleKillAura(value)	
Combat.KillAuraActive = value
	if value then
		Logger.log("COMBAT", "Kill Aura Inicializado.")
		task.spawn(function()
			while Combat.KillAuraActive do
local __DARKLUA_CONTINUE_3=false repeat				task.wait(0.1) -- Evita rate-limit de rede
				
				local character = LocalPlayer.Character
				if not character then __DARKLUA_CONTINUE_3=true break end
				local hrp = (character:FindFirstChild("HumanoidRootPart") )				
local tool = character:FindFirstChildOfClass("Tool")
				
				if hrp and tool then
					-- Busca alvos válidos no Workspace de monstros/inimigos
					for _, enemy in ipairs(workspace:GetChildren()) do
						if enemy:IsA("Model") and enemy ~= character then
							local enemyHrp = (enemy:FindFirstChild("HumanoidRootPart") )							
local enemyHum = enemy:FindFirstChildOfClass("Humanoid")
							
							if enemyHrp and enemyHum and enemyHum.Health > 0 then
								local distance = (hrp.Position - enemyHrp.Position).Magnitude
								if distance <= 18 then
									-- Executa o bypass e disparo legítimo definidos no seu network.luau
									Network.sendCombatStrike(tool, {
										Humanoid = enemyHum,
										RootPart = enemyHrp
									})
								end
							end
						end
					end
				end
__DARKLUA_CONTINUE_3=true until true if not __DARKLUA_CONTINUE_3 then break end			end
		end)
	else
		Logger.log("INFO", "Kill Aura Desativado.")
	end
end

function Combat.Unload()	
Combat.KillAuraActive = false
end

return Combat
end function __DARKLUA_BUNDLE_MODULES.d()local v=__DARKLUA_BUNDLE_MODULES.cache.d if not v then v={c=__modImpl()}__DARKLUA_BUNDLE_MODULES.cache.d=v end return v.c end end do local function __modImpl()--!strict

local Players = game:GetService("Players")
local CoreGui = (function()
	local ok, s = pcall(function() return game:GetService("CoreGui") end)
	return (ok and s) or nil
end)()
-- v1.57: no cliente real a CoreGui e' nil (identidade 2). Sem guarda, indexar o resultado estourava no load
-- deste modulo e o `pcall(require)` do main.luau engolia o erro (Initialize nunca rodava). O container cai no
-- PlayerGui, que e' onde o main.luau ja' poe a janela (main.luau:240).
local function espContainer()
	if CoreGui then return CoreGui end
	return game:GetService("Players").LocalPlayer:WaitForChild("PlayerGui", 5)
end













local LocalPlayer = Players.LocalPlayer
local Visuals= {
	ESPActive = false,
	FullBrightActive = false,
	EntitiesConnection = nil,
	ESPFolder = nil ,
	ToggleESP = nil ,
	ToggleFullBright = nil ,
	ClassifyEntity = nil ,
	Unload = nil 
}

-- Inicializa container seguro que não colide na CoreGui
local function getESPFolder()	
local folder = espContainer():FindFirstChild("Glorybound_ESP_Cache")
	if not folder then
		folder = Instance.new("Folder")
		folder.Name = "Glorybound_ESP_Cache"
		folder.Parent = espContainer()
	end
	return folder 
end
Visuals.ESPFolder = getESPFolder()

-- 🎯 RESOLUÇÃO DO SCANNER DE NPC / CLASSIFIER DE ENTIDADES CORRIGIDO
function Visuals.ClassifyEntity(model)	
local name = string.lower(model.Name)
	
	-- Lista explícita de exceções de Instrutores / NPCs Avançados do Lobby que não possuem tags genéricas
	local staticNPCs = {
		["berserker"] = true,
		["tutor"] = true,
		["instructor"] = true,
		["blacksmith"] = true,
		["shopkeeper"] = true,
		["questmaster"] = true
	}
	
	if staticNPCs[name] then
		return "NPC"
	end
	
	-- Heurísticas adicionais de decorações, estátuas e proximidade com o spawnpoint
	if model:FindFirstChild("NPC") or model:FindFirstChild("Dialogue") or model:GetAttribute("IsNPC") == true then
		return "NPC"
	end
	
	if Players:GetPlayerFromCharacter(model) then
		return "Player"
	end
	
	return "Monster"
end

local function applyESP(model)
	if not Visuals.ESPActive then return end
	if model == LocalPlayer.Character then return end
	if model:FindFirstChild("GloryHighlight") then return end
	
	local hrp = model:FindFirstChild("HumanoidRootPart")
	if not hrp then return end
	
	local entityType = Visuals.ClassifyEntity(model)
	
	-- Se for classificado como NPC pacífico (incluindo o Berserker), pintamos de verde
	-- Se for Monstro/Mob, pintamos de Laranja/Vermelho
	local highlightColor = Color3.fromRGB(255, 100, 0) -- Monster Default
	if entityType == "NPC" then
		highlightColor = Color3.fromRGB(0, 255, 100) -- NPC Pacífico
	elseif entityType == "Player" then
		highlightColor = Color3.fromRGB(0, 180, 255) -- Outros Players
	end
	
	local highlight = Instance.new("Highlight")
	highlight.Name = "GloryHighlight"
	highlight.FillColor = highlightColor
	highlight.FillTransparency = 0.5
	highlight.OutlineColor = Color3.fromRGB(255, 255, 255)
	highlight.OutlineTransparency = 0.2
	highlight.Adornee = model
	highlight.Parent = Visuals.ESPFolder
end

function Visuals.ToggleESP(value)	
Visuals.ESPActive = value
	if value then
		for _, child in ipairs(workspace:GetDescendants()) do
			if child:IsA("Model") and child:FindFirstChild("HumanoidRootPart") then
				applyESP(child)
			end
		end
		
		Visuals.EntitiesConnection = workspace.DescendantAdded:Connect(function(descendant)
			if descendant:IsA("Model") then
				task.defer(function()
					if descendant:FindFirstChild("HumanoidRootPart") then
						applyESP(descendant)
					end
				end)
			end
		end)
	else
		if Visuals.EntitiesConnection then
			Visuals.EntitiesConnection:Disconnect()
			Visuals.EntitiesConnection = nil
		end
		Visuals.ESPFolder:ClearAllChildren()
	end
end

function Visuals.ToggleFullBright(value)	
Visuals.FullBrightActive = value
	local Lighting = game:GetService("Lighting")
	if value then
		task.spawn(function()
			while Visuals.FullBrightActive do
				Lighting.Ambient = Color3.fromRGB(255, 255, 255)
				Lighting.OutdoorAmbient = Color3.fromRGB(255, 255, 255)
				Lighting.Brightness = 2
				Lighting.ClockTime = 14
				task.wait(1)
			end
		end)
	else
		-- 🔥 RESET NATIVO: Restaura os valores padrões de iluminação do jogo ao desativar
		Lighting.Ambient = Color3.fromRGB(128, 128, 128)
		Lighting.OutdoorAmbient = Color3.fromRGB(128, 128, 128)
		Lighting.Brightness = 1
		Lighting.ClockTime = 12
	end
end


function Visuals.Unload()	
Visuals.ToggleESP(false)
	Visuals.FullBrightActive = false
end

return Visuals
end function __DARKLUA_BUNDLE_MODULES.e()local v=__DARKLUA_BUNDLE_MODULES.cache.e if not v then v={c=__modImpl()}__DARKLUA_BUNDLE_MODULES.cache.e=v end return v.c end end do local function __modImpl()--[[
    GloryBound - Optimized Damage Meter & QoL Inspect Hook
    Versão Módulo Darklua / Wave Compiler Compatível
--]]


local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local Workspace = game:GetService("Workspace")

local LocalPlayer = Players.LocalPlayer
local Heartbeat = RunService.Heartbeat

-- =============================================================================
-- [ESTADO EXPORTADO]
-- =============================================================================
local dpsModule = {}

local CombatState = {
    History = {},      -- Armazena: { TotalDamage = num, DPSWindow = {}, IsQuitter = bool, OriginalName = str }
    ActiveMobs = {},   -- Cache de MobModel -> { LastHealth = num, LastChecked = num }
    TotalWaveDamage = 0
}

-- Expõe o estado para ser lido no main.luau se necessário
dpsModule.CombatState = CombatState

local UIConfig = {
    ThrottlingInterval = 0.1,
    LastUIUpdate = 0
}

-- Inicializa o cache para jogadores existentes
local function initPlayerCache(player)
    if not CombatState.History[player.Name] then
        CombatState.History[player.Name] = {
            TotalDamage = 0,
            DPSWindow = {},
            IsQuitter = false,
            OriginalName = player.Name
        }
    end
end

for _, player in ipairs(Players:GetPlayers()) do
    initPlayerCache(player)
end

Players.PlayerAdded:Connect(initPlayerCache)

-- MODIFICAÇÃO 1: Tratamento Anti-Bug para Quitters (Apenas congela e marca)
Players.PlayerRemoving:Connect(function(player)
    local pData = CombatState.History[player.Name]
    if pData and pData.TotalDamage > 0 then
        pData.IsQuitter = true
        pData.DPSWindow = {}
        warn("[DamageMeter] Jogador " .. player.Name .. " quitou do Coliseu. Dados congelados.")
    elseif pData then
        CombatState.History[player.Name] = nil
    end
end)

-- =============================================================================
-- [MODIFICAÇÃO 2: ENGENHARIA REVERSA DA UI - PROFILE HOOK]
-- =============================================================================
function dpsModule.setupProfileHook(playerRowButton, playerName)
    if not playerRowButton or not playerRowButton:IsA("GuiButton") then return end

    playerRowButton.MouseButton1Click:Connect(function()
        local targetPlayer = Players:FindFirstChild(playerName)
        
        if not targetPlayer then
            warn("[ProfileHook] Não é possível inspecionar. O jogador " .. playerName .. " não está mais no servidor.")
            return
        end

        local pcallSuccess, pcallError = pcall(function()
            local playerGui = LocalPlayer:FindFirstChildOfClass("PlayerGui")
            if not playerGui then return end

            local targetUIFrame = nil
            local targetValueObject = nil

            local possibleUINames = {"Profile", "Inspect", "Menu", "ProfileFrame", "InspectUI"}
            local possibleValueNames = {"Target", "Player", "TargetPlayer", "SelectedPlayer"}

            for _, uiName in ipairs(possibleUINames) do
                for _, desc in ipairs(playerGui:GetDescendants()) do
                    if desc.Name == uiName and (desc:IsA("Frame") or desc:IsA("ScreenGui")) then
                        targetUIFrame = desc
                        break
                    end
                end
                if targetUIFrame then break end
            end

            if targetUIFrame then
                for _, desc in ipairs(targetUIFrame:GetDescendants()) do
                    for _, valName in ipairs(possibleValueNames) do
                        if desc.Name == valName and desc:IsA("ObjectValue") then
                            targetValueObject = desc
                            break
                        end
                    end
                    if targetValueObject then break end
                end
            end

            if targetUIFrame and targetValueObject then
                targetValueObject.Value = targetPlayer
                targetUIFrame.Visible = true
                
                if targetUIFrame:IsA("ScreenGui") then
                    targetUIFrame.Enabled = true
                end

                local parentFrame = targetUIFrame.Parent
                while parentFrame and parentFrame:IsA("Frame") do
                    parentFrame.Visible = true
                    parentFrame = parentFrame.Parent
                end

                print("[ProfileHook] Sucesso ao forçar inspeção nativa de: " .. targetPlayer.Name)
            else
                warn("[ProfileHook] Estrutura de UI nativa não localizada pelos padrões estipulados.")
            end
        end)

        if not pcallSuccess then
            warn("[ProfileHook] Erro crítico ao tentar injetar estado de UI: " .. tostring(pcallError))
        end
    end)
end

-- =============================================================================
-- [RASTREAMENTO DE DANO DE ALTA PERFORMANCE (LUAU CO-OP)]
-- =============================================================================
local function getAttackerFromTag(mobModel)
    local tags = {"Creator", "Attacker", "DamageTag"}
    for _, tagName in ipairs(tags) do
        local tag = mobModel:FindFirstChild(tagName)
        if tag and tag:IsA("ObjectValue") and tag.Value and tag.Value:IsA("Player") then
            return tag.Value
        end
    end
    return nil
end

local function trackMob(mob)
    local humanoid = mob:FindFirstChildOfClass("Humanoid")
    if not humanoid or Players:GetPlayerFromCharacter(mob) then return end

    CombatState.ActiveMobs[mob] = {
        LastHealth = humanoid.Health,
        LastChecked = os.clock()
    }

    local connection
    connection = humanoid.HealthChanged:Connect(function(currentHealth)
        if not mob:IsDescendantOf(Workspace) or currentHealth <= 0 then
            CombatState.ActiveMobs[mob] = nil
            connection:Disconnect()
            return
        end

        local data = CombatState.ActiveMobs[mob]
        if not data then return end

        local damageDealt = data.LastHealth - currentHealth
        data.LastHealth = currentHealth

        if damageDealt > 0 then
            local attacker = getAttackerFromTag(mob)
            
            if not attacker then
                local closestPlayer = nil
                local shortestDistance = math.huge
                for _, player in ipairs(Players:GetPlayers()) do
                    if player.Character and player.Character:FindFirstChild("HumanoidRootPart") and mob:FindFirstChild("HumanoidRootPart") then
                        local dist = (player.Character.HumanoidRootPart.Position - mob.HumanoidRootPart.Position).Magnitude
                        if dist < shortestDistance and dist < 25 then
                            shortestDistance = dist
                            closestPlayer = player
                        end
                    end
                end
                attacker = closestPlayer
            end

            if attacker then
                local pData = CombatState.History[attacker.Name]
                if pData and not pData.IsQuitter then
                    pData.TotalDamage = pData.TotalDamage + damageDealt
                    table.insert(pData.DPSWindow, {time = os.clock(), damage = damageDealt})
                    CombatState.TotalWaveDamage = CombatState.TotalWaveDamage + damageDealt
                end
            end
        end
    end)
end

Workspace.DescendantAdded:Connect(function(descendant)
    if descendant:IsA("Model") and descendant:FindFirstChildOfClass("Humanoid") then
        task.spawn(trackMob, descendant)
    end
end)

for _, desc in ipairs(Workspace:GetDescendants()) do
    if desc:IsA("Model") and desc:FindFirstChildOfClass("Humanoid") then
        task.spawn(trackMob, desc)
    end
end

-- =============================================================================
-- [ORGANIZAÇÃO DO RANKING INTERNO]
-- =============================================================================
local function calculateCurrentDPS(pData)
    if pData.IsQuitter then return 0 end
    
    local now = os.clock()
    local windowDuration = 3.0
    local totalDamageInWindow = 0
    
    for i = #pData.DPSWindow, 1, -1 do
        local hit = pData.DPSWindow[i]
        if now - hit.time <= windowDuration then
            totalDamageInWindow = totalDamageInWindow + hit.damage
        else
            table.remove(pData.DPSWindow, i)
        end
    end
    
    return math.round(totalDamageInWindow / windowDuration)
end

function dpsModule.getSortedStats()
    local sortedPlayers = {}
    for name, data in pairs(CombatState.History) do
        table.insert(sortedPlayers, {
            Name = name, 
            TotalDamage = data.TotalDamage, 
            CurrentDPS = calculateCurrentDPS(data), 
            IsQuitter = data.IsQuitter,
            Percent = CombatState.TotalWaveDamage > 0 and math.round((data.TotalDamage / CombatState.TotalWaveDamage) * 100) or 0
        })
    end

    table.sort(sortedPlayers, function(a, b)
        return a.TotalDamage > b.TotalDamage
    end)

    return sortedPlayers
end

-- CRUCIAL PARA O DARKLUA: Retorna o módulo estruturado
-- NO FINAL DO SEU SRC/DPS.LUAU (Imediatamente antes do return dpsModule):
local globalTable = (_G )
globalTable.CombatStats = dpsModule
return dpsModule
end function __DARKLUA_BUNDLE_MODULES.f()local v=__DARKLUA_BUNDLE_MODULES.cache.f if not v then v={c=__modImpl()}__DARKLUA_BUNDLE_MODULES.cache.f=v end return v.c end end do local function __modImpl()--!strict
-- src/script.luau

-- Extensões explícitas necessárias para o bundler do Darklua

local Farm = __DARKLUA_BUNDLE_MODULES.a()
local Combat = __DARKLUA_BUNDLE_MODULES.d()
local Visuals = __DARKLUA_BUNDLE_MODULES.e()
local Logger = __DARKLUA_BUNDLE_MODULES.c()
local DPS = __DARKLUA_BUNDLE_MODULES.f()

local Controller = {}
local currentMeterFrame= nil

-- Ciclo de Hot-Reload Limpo
if _G.GloryboundFeaturesActive then
	if typeof(_G.GloryboundUnload) == "function" then
		pcall(_G.GloryboundUnload)
	end
end
_G.GloryboundFeaturesActive = true

_G.GloryboundUnload = function()
	Farm.Unload()
	Combat.Unload()
	Visuals.Unload()
	DPS.Stop()
	if currentMeterFrame then
		currentMeterFrame:Destroy()
		currentMeterFrame = nil
	end
	_G.GloryboundFeaturesActive = nil
	_G.GloryboundUnload = nil
	Logger.log("INFO", "✦ Instâncias e loops anteriores limpos incluindo DPS Meter.")
end

-- 🔥 Nome alterado para .Initialize para casar perfeitamente com a chamada do seu main.luau
function Controller.Initialize(Window)
	-- 1. Aba: Automação de Farm
	local FarmTab = Window:CreateTab("Farm")
	FarmTab:AddToggle("Auto Farm", false, function(state)
		Farm.Toggle(state)
	end)
	FarmTab:AddToggle("Atras dos monstros", false, function(state)
		Farm.ToggleBehindPosition(state)
	end)

	-- 2. Aba: Módulos de Combate
	local CombatTab = Window:CreateTab("Combate")
	CombatTab:AddToggle("Kill-aura", false, function(state)
		Combat.ToggleKillAura(state)
	end)

	-- 3. Aba: Modelos Visuais
	local VisualsTab = Window:CreateTab("Screen")
	VisualsTab:AddToggle("ESP", false, function(state)
		Visuals.ToggleESP(state)
	end)
	VisualsTab:AddToggle("FullBright", false, function(state)
		Visuals.ToggleFullBright(state)
	end)
	
	VisualsTab:AddToggle("Realtime Damage Meter", false, function(state)
		if state then
			if not currentMeterFrame then
				local searchFrame = (function() local ok, cg = pcall(function() return game:GetService("CoreGui") end) return (ok and cg) or game:GetService("Players").LocalPlayer:FindFirstChild("PlayerGui") end)():FindFirstChild("Glorybound_Refined_UI") 
					or game:GetService("Players").LocalPlayer:WaitForChild("PlayerGui"):FindFirstChild("Glorybound_Refined_UI")
				
				if searchFrame then
					local content = searchFrame:FindFirstChild("MainWindow", true)
					if content then
						-- Captura o contêiner dinâmico gerado pelo name correspondente na sua biblioteca
						local screenContent = (content:FindFirstChild("Screen_Content", true) )						
if screenContent then
							local meterFrame = Instance.new("Frame")
							meterFrame.Name = "DamageMeterDisplay"
							meterFrame.Size = UDim2.new(1, 0, 0, 160)
							meterFrame.BackgroundTransparency = 1
							meterFrame.Parent = screenContent
							currentMeterFrame = meterFrame
						end
					end
				end
			end
			
			if currentMeterFrame then
				currentMeterFrame.Visible = true
				DPS.Start(currentMeterFrame)
			end
		else
			DPS.Stop()
			if currentMeterFrame then
				currentMeterFrame.Visible = false
				for _, child in ipairs(currentMeterFrame:GetChildren()) do
					if not child:IsA("UIListLayout") then child:Destroy() end
				end
			end
		end
	end)

	Logger.log("INFO", "🚀 Features amarradas aos elementos nativos da UI.")
end

-- Retorno obrigatório exigido pelo Darklua
return Controller
end function __DARKLUA_BUNDLE_MODULES.g()local v=__DARKLUA_BUNDLE_MODULES.cache.g if not v then v={c=__modImpl()}__DARKLUA_BUNDLE_MODULES.cache.g=v end return v.c end end end--!strict

local TweenService = game:GetService("TweenService")
local UserInputService = game:GetService("UserInputService")
local CoreGui = game:GetService("CoreGui")
















local LibraryInstance= {} 
local _LibraryMetatable = { __index = LibraryInstance }

local Theme = {
    Background = Color3.fromRGB(11, 11, 14),
    Sidebar = Color3.fromRGB(16, 16, 21),
    Accent = Color3.fromRGB(0, 162, 255),
    Element = Color3.fromRGB(22, 22, 30),
    ElementHover = Color3.fromRGB(28, 28, 39),
    Text = Color3.fromRGB(245, 245, 250),
    TextMuted = Color3.fromRGB(130, 130, 142),
    Border = Color3.fromRGB(32, 32, 45),
    Topbar = Color3.fromRGB(20, 20, 27)
}
local currentGlobal = (_G )

currentGlobal.forceInspectPlayer = function(playerName)
    local targetPlayer = game.Players:FindFirstChild(playerName)
    if not targetPlayer then return end

    local pcallSuccess, pcallError = pcall(function()
        local playerGui = game.Players.LocalPlayer:FindFirstChildOfClass("PlayerGui")
        local replicatedStorage = game:GetService("ReplicatedStorage")
        
        -- 1. SOLICITAÇÃO COMPLETA DE REDE VIA USERID (PUXA DADOS REAIS DE STATUS)
        local remotesFolder = replicatedStorage:FindFirstChild("Remotes")
        local profileRemote = remotesFolder and remotesFolder:FindFirstChild("ProfileRequest") or replicatedStorage:FindFirstChild("ProfileRequest", true)
        
        if profileRemote and profileRemote:IsA("RemoteEvent") then
            profileRemote:FireServer(targetPlayer.UserId)
            print("[ProfileHook] Sockets de rede injetados para o UserId: " .. tostring(targetPlayer.UserId))
        end

        -- 2. ABRE A INTERFACE NATIVA DO JOGO E ARRUMA OS COMPONENTES TRAVADOS
        if playerGui then
            for _, desc in ipairs(playerGui:GetDescendants()) do
local __DARKLUA_CONTINUE_19=false repeat                -- Ignora sua biblioteca de UI do cheat Premium
                if desc:IsDescendantOf(playerGui:FindFirstChild("Glorybound Premium") or desc) or desc.Name:match("Glorybound") then
__DARKLUA_CONTINUE_19=true                    break
                end

                local nameL = desc.Name:lower()
                if nameL == "profilemodal" or nameL == "profilecontent" or nameL == "profileframe" then
                    
                    -- Torna o frame e suas ScreenGuis ativas de forma segura
                    if desc:IsA("ScreenGui") then 
                        desc.Enabled = true 
                    elseif desc:IsA("GuiObject") then 
                        desc.Visible = true 
                    end
                    
                    -- Atualiza a referência de valor interna do jogo
                    local targetValueObject = desc:FindFirstChild("TargetPlayer", true) 
                        or desc:FindFirstChild("SelectedPlayer", true) 
                        or desc:FindFirstChild("Player", true) 
                        or desc:FindFirstChildOfClass("ObjectValue")

                    if targetValueObject and targetValueObject:IsA("ObjectValue") then
                        targetValueObject.Value = targetPlayer
                    end

                    -- A) CORREÇÃO DO BONECO 3D VAZIO: Pega a caixinha de Viewport do jogo e força o desenho do boneco
                    local gameViewport = desc:FindFirstChildOfClass("ViewportFrame") or desc:FindFirstChild("Viewport", true) or desc:FindFirstChild("Stage", true)
                    if gameViewport and gameViewport:IsA("ViewportFrame") and targetPlayer.Character then
                        gameViewport.CurrentCamera = workspace.CurrentCamera
                        -- Limpa clones travados ou em branco anteriores
                        for _, oldChild in ipairs(gameViewport:GetChildren()) do
                            if oldChild:IsA("Model") then oldChild:Destroy() end
                        end
                        
                        -- Permite a clonagem e desenha as armaduras reais do Gladiador alvo na caixinha marrom
                        targetPlayer.Character.Archivable = true
                        local charClone = targetPlayer.Character:Clone()
                        if charClone then
                            charClone.Parent = gameViewport
                            local hrp = charClone:FindFirstChild("HumanoidRootPart") or charClone:FindFirstChild("Torso")
                            if hrp and hrp:IsA("BasePart") then
                                -- Posiciona a câmera interna perfeitamente olhando o tronco do boneco
                                local cam = Instance.new("Camera")
                                cam.FieldOfView = 50
                                cam.CFrame = CFrame.new(hrp.Position + (hrp.CFrame.LookVector * 5.5) + Vector3.new(0, 0.5, 0), hrp.Position + Vector3.new(0, 0.2, 0))
                                gameViewport.CurrentCamera = cam
                                cam.Parent = gameViewport
                            end
                        end
                        gameViewport.ImageTransparency = 0
                    end

                    -- B) BOTÃO DE ESCAPE DE SEGURANÇA ANTI-RELOG: 
                    -- Procura o botão "X" original do GloryBound e injeta um gatilho de fechamento indestrutível nele
                    local closeX = desc:FindFirstChild("Close", true) or desc:FindFirstChild("CloseButton", true) or desc:FindFirstChild("X", true)
                    if closeX and (closeX:IsA("TextButton") or closeX:IsA("ImageButton")) then
                        -- Cria uma sobrecapa invisível de clique por cima do botão bugado do jogo
                        local safetyBypassBtn = closeX:FindFirstChild("SafetyClose_Hook")
                        if not safetyBypassBtn then
                            local newBtn = Instance.new("TextButton")
                            newBtn.Name = "SafetyClose_Hook"
                            newBtn.Size = UDim2.new(1, 0, 1, 0)
                            newBtn.Position = UDim2.new(0, 0, 0, 0)
                            newBtn.BackgroundTransparency = 1
                            newBtn.Text = ""
                            newBtn.ZIndex = 999 -- Fica no topo absoluto do clique
                            newBtn.Parent = closeX
                            
                            newBtn.MouseButton1Click:Connect(function()
                                -- Se você clicar no "X", o nosso cheat intercepta e fecha o painel inteiro na hora sem travar
                                if desc:IsA("ScreenGui") then desc.Enabled = false else desc.Visible = false end
                                -- Se o jogo usar uma ScreenGui ancestral no topo, localiza e desliga ela
                                local screenMother = desc:FindFirstAncestorOfClass("ScreenGui")
                                if screenMother then screenMother.Enabled = false end
                                print("[ProfileHook] Menu de perfil fechado com sucesso pelo Botao de Seguranca!")
                            end)
                        end
                    end
                    
                    -- Sobe ligando os frames ancestrais ocultos
                    local parentFrame = desc.Parent
                    while parentFrame and parentFrame ~= playerGui and parentFrame:IsA("GuiObject") do
                        parentFrame.Visible = true
                        parentFrame = parentFrame.Parent
                    end
                end
__DARKLUA_CONTINUE_19=true until true if not __DARKLUA_CONTINUE_19 then break end            end
        end
        
        print("[ProfileHook] Sincronizacao de dados reais concluidos para: " .. targetPlayer.Name)
    end)
    if not pcallSuccess then warn("[ProfileHook] Erro de runtime estrutural: " .. tostring(pcallError)) end
end
local function tween(instance, info, propertyTable)
    local t = TweenService:Create(instance, info, propertyTable)
    t:Play()
end

local function makeInteractable(windowFrame, dragZone, resizeHandle)
    local dragging = false
    local dragInput= nil
    local dragStart= Vector3.zero
    local startPos= UDim2.new()

    dragZone.InputBegan:Connect(function(input)
        if input.UserInputType == Enum.UserInputType.MouseButton1 or input.UserInputType == Enum.UserInputType.Touch then
            dragging = true
            dragInput = input
            dragStart = input.Position
            startPos = windowFrame.Position

            input.Changed:Connect(function()
                if input.UserInputState == Enum.UserInputState.End then
                    dragging = false
                    dragInput = nil
                end
            end)
        end
    end)

    UserInputService.InputChanged:Connect(function(input)
        if dragging and (input == dragInput or input.UserInputType == Enum.UserInputType.MouseMovement or input.UserInputType == Enum.UserInputType.Touch) then
            local delta = input.Position - dragStart
            windowFrame.Position = UDim2.new(
                startPos.X.Scale,
                startPos.X.Offset + delta.X,
                startPos.Y.Scale,
                startPos.Y.Offset + delta.Y
            )
        end
    end)

    local resizing = false
    local resizeInput= nil
    local resizeStart= Vector3.zero
    local startSize= Vector2.zero

    resizeHandle.InputBegan:Connect(function(input)
        if input.UserInputType == Enum.UserInputType.MouseButton1 or input.UserInputType == Enum.UserInputType.Touch then
            resizing = true
            resizeInput = input
            resizeStart = input.Position
            startSize = Vector2.new(windowFrame.AbsoluteSize.X, windowFrame.AbsoluteSize.Y)

            input.Changed:Connect(function()
                if input.UserInputState == Enum.UserInputState.End then
                    resizing = false
                    resizeInput = nil
                end
            end)
        end
    end)

    UserInputService.InputChanged:Connect(function(input)
        if resizing and (input == resizeInput or input.UserInputType == Enum.UserInputType.MouseMovement or input.UserInputType == Enum.UserInputType.Touch) then
            local delta = input.Position - resizeStart
            local newX = math.clamp(startSize.X + delta.X, 480, 900)
            local newY = math.clamp(startSize.Y + delta.Y, 320, 650)
            windowFrame.Size = UDim2.new(0, newX, 0, newY)
        end
    end)
end

function LibraryInstance.CreateWindow(self, title)    
local CollectionService = game:GetService("CollectionService")
    local UI_TAG = "Glorybound_Premium_Unique_UI_Tag"

    for _, oldInstance in CollectionService:GetTagged(UI_TAG) do
        if oldInstance:IsA("ScreenGui") then
            oldInstance:Destroy()
        end
    end

    local screenGui = Instance.new("ScreenGui")
    screenGui.Name = "Glorybound_Refined_UI"
    screenGui.ResetOnSpawn = false
    screenGui.IgnoreGuiInset = true
    screenGui.DisplayOrder = 999999
    CollectionService:AddTag(screenGui, UI_TAG)
    
    local _ = pcall(function() screenGui.Parent = CoreGui end)
    if not screenGui.Parent then
        local lp = game:GetService("Players").LocalPlayer
        if lp then screenGui.Parent = lp:WaitForChild("PlayerGui", 5) end
    end

    local mainWindow = Instance.new("Frame")
    mainWindow.Name = "MainWindow"
    mainWindow.Size = UDim2.new(0, 560, 0, 380)
    mainWindow.Position = UDim2.new(0.5, 0, 0.5, 0)
    mainWindow.AnchorPoint = Vector2.new(0.5, 0.5)
    mainWindow.BackgroundColor3 = Theme.Background
    mainWindow.BorderSizePixel = 0
    mainWindow.Active = true
    mainWindow.ClipsDescendants = true
    mainWindow.Parent = screenGui

    local mainCorner = Instance.new("UICorner")
    mainCorner.CornerRadius = UDim.new(0, 8)
    mainCorner.Parent = mainWindow

    local mainStroke = Instance.new("UIStroke")
    mainStroke.Color = Theme.Border
    mainStroke.Thickness = 1
    mainStroke.Parent = mainWindow

    -- Topbar dedicada para isolamento dos botões e controle do Drag
    local topbar = Instance.new("Frame")
    topbar.Name = "Topbar"
    topbar.Size = UDim2.new(1, 0, 0, 38)
    topbar.BackgroundColor3 = Theme.Topbar
    topbar.BorderSizePixel = 0
    topbar.ZIndex = 4
    topbar.Parent = mainWindow

    local topbarLine = Instance.new("Frame")
    topbarLine.Size = UDim2.new(1, 0, 0, 1)
    topbarLine.Position = UDim2.new(0, 0, 1, -1)
    topbarLine.BackgroundColor3 = Theme.Border
    topbarLine.BorderSizePixel = 0
    topbarLine.ZIndex = 4
    topbarLine.Parent = topbar

    local titleLabel = Instance.new("TextLabel")
    titleLabel.Name = "Title"
    titleLabel.Text = title
    titleLabel.Size = UDim2.new(1, -60, 1, 0)
    titleLabel.Position = UDim2.new(0, 14, 0, 0)
    titleLabel.TextColor3 = Theme.Text
    titleLabel.Font = Enum.Font.GothamBold
    titleLabel.TextSize = 13
    titleLabel.TextXAlignment = Enum.TextXAlignment.Left
    titleLabel.BackgroundTransparency = 1
    titleLabel.ZIndex = 4
    titleLabel.Parent = topbar

    local toggleButton = Instance.new("TextButton")
    toggleButton.Name = "ToggleUI"
    toggleButton.Size = UDim2.new(0, 24, 0, 24)
    toggleButton.Position = UDim2.new(1, -34, 0.5, -12)
    toggleButton.BackgroundColor3 = Theme.Element
    toggleButton.Text = "×"
    toggleButton.TextColor3 = Theme.TextMuted
    toggleButton.Font = Enum.Font.GothamBold
    toggleButton.TextSize = 14
    toggleButton.ZIndex = 5
    toggleButton.Parent = topbar

    local toggleCorner = Instance.new("UICorner")
    toggleCorner.CornerRadius = UDim.new(0, 6)
    toggleCorner.Parent = toggleButton

    local toggleStroke = Instance.new("UIStroke")
    toggleStroke.Color = Theme.Border
    toggleStroke.Thickness = 1
    toggleStroke.Parent = toggleButton

    -- Sidebar com tamanho em pixels fixos para evitar que amasse no resize
    local sidebar = Instance.new("Frame")
    sidebar.Name = "Sidebar"
    sidebar.Size = UDim2.new(0, 150, 1, -38)
    sidebar.Position = UDim2.new(0, 0, 0, 38)
    sidebar.BackgroundColor3 = Theme.Sidebar
    sidebar.BorderSizePixel = 0
    sidebar.Parent = mainWindow

    local sidebarRightLine = Instance.new("Frame")
    sidebarRightLine.Size = UDim2.new(0, 1, 1, 0)
    sidebarRightLine.Position = UDim2.new(1, -1, 0, 0)
    sidebarRightLine.BackgroundColor3 = Theme.Border
    sidebarRightLine.BorderSizePixel = 0
    sidebarRightLine.Parent = sidebar

    local tabList = Instance.new("ScrollingFrame")
    tabList.Name = "TabList"
    tabList.Size = UDim2.new(1, 0, 1, -16)
    tabList.Position = UDim2.new(0, 0, 0, 8)
    tabList.BackgroundTransparency = 1
    tabList.CanvasSize = UDim2.new(0, 0, 0, 0)
    tabList.ScrollBarThickness = 0
    tabList.Parent = sidebar

    local tabLayout = Instance.new("UIListLayout")
    tabLayout.Padding = UDim.new(0, 4)
    tabLayout.HorizontalAlignment = Enum.HorizontalAlignment.Center
    tabLayout.Parent = tabList

    -- Container de conteúdo com ajuste automático em pixels baseado no tamanho da sidebar e topbar
    local contentContainer = Instance.new("Frame")
    contentContainer.Name = "ContentContainer"
    contentContainer.Size = UDim2.new(1, -166, 1, -54)
    contentContainer.Position = UDim2.new(0, 156, 0, 46)
    contentContainer.BackgroundTransparency = 1
    contentContainer.Parent = mainWindow

    local resizeHandle = Instance.new("Frame")
    resizeHandle.Name = "ResizeHandle"
    resizeHandle.Size = UDim2.new(0, 15, 0, 15)
    resizeHandle.Position = UDim2.new(1, -15, 1, -15)
    resizeHandle.BackgroundTransparency = 1
    resizeHandle.Active = true
    resizeHandle.ZIndex = 6
    resizeHandle.Parent = mainWindow

    makeInteractable(mainWindow, topbar, resizeHandle)

    local uiVisible = true
    local originalSize = mainWindow.Size
    
    local function setUIVisibility(visible)
        uiVisible = visible
        if uiVisible then
            toggleButton.Text = "×"
            sidebar.Visible = true
            contentContainer.Visible = true
            resizeHandle.Visible = true
            tween(mainWindow, TweenInfo.new(0.25, Enum.EasingStyle.Quad, Enum.EasingDirection.Out), {Size = originalSize})
        else
            originalSize = mainWindow.Size
            toggleButton.Text = "＋"
            sidebar.Visible = false
            contentContainer.Visible = false
            resizeHandle.Visible = false
tween(mainWindow, TweenInfo.new(0.25, Enum.EasingStyle.Quad, Enum.EasingDirection.Out), {Size = UDim2.new(0, 220, 0, 38)})
end
end
toggleButton.MouseButton1Click:Connect(function() setUIVisibility(not uiVisible) end)
UserInputService.InputBegan:Connect(function(i, p) if not p and i.KeyCode == Enum.KeyCode.LeftControl then setUIVisibility(not uiVisible) end end)
local windowObject= {} 
local currentTabFrame= nil
local tabsCount = 0
function windowObject.CreateTab(self, name)
tabsCount = tabsCount + 1
local tabButton = Instance.new("TextButton")
tabButton.Name = name .. "_Button"
tabButton.Size = UDim2.new(0, 134, 0, 30)
tabButton.BackgroundColor3 = Theme.Sidebar
tabButton.Text = name
tabButton.TextColor3 = Theme.TextMuted
tabButton.Font = Enum.Font.GothamBold
tabButton.TextSize = 11
tabButton.BorderSizePixel = 0
tabButton.TextXAlignment = Enum.TextXAlignment.Left
tabButton.Parent = tabList
local btnPadding = Instance.new("UIPadding")
btnPadding.PaddingLeft = UDim.new(0, 12)
btnPadding.Parent = tabButton
local btnCorner = Instance.new("UICorner")
btnCorner.CornerRadius = UDim.new(0, 5)
btnCorner.Parent = tabButton
local tabFrame = Instance.new("ScrollingFrame")
tabFrame.Name = name .. "_Content"
tabFrame.Size = UDim2.new(1, 0, 1, 0)
tabFrame.BackgroundTransparency = 1
tabFrame.Visible = false
tabFrame.CanvasSize = UDim2.new(0, 0, 0, 0)
tabFrame.ScrollBarThickness = 2
tabFrame.ScrollBarImageColor3 = Theme.Border
tabFrame.Parent = contentContainer
local contentLayout = Instance.new("UIListLayout")
contentLayout.Padding = UDim.new(0, 5)
contentLayout.Parent = tabFrame
contentLayout:GetPropertyChangedSignal("AbsoluteContentSize"):Connect(function()
tabFrame.CanvasSize = UDim2.new(0, 0, 0, contentLayout.AbsoluteContentSize.Y + 5)
end)
if tabsCount == 1 then
tabFrame.Visible = true
currentTabFrame = tabFrame
tabButton.TextColor3 = Theme.Accent
tabButton.BackgroundColor3 = Theme.Element
end
tabButton.MouseButton1Click:Connect(function()
if currentTabFrame then currentTabFrame.Visible = false end
tabFrame.Visible = true
currentTabFrame = tabFrame
for _, btn in tabList:GetChildren() do
if btn:IsA("TextButton") then
tween(btn, TweenInfo.new(0.15, Enum.EasingStyle.Quad), {TextColor3 = Theme.TextMuted, BackgroundColor3 = Theme.Sidebar})
end
end
tween(tabButton, TweenInfo.new(0.15, Enum.EasingStyle.Quad), {TextColor3 = Theme.Accent, BackgroundColor3 = Theme.Element})
end)
local tabObject= {} 
function tabObject.AddToggle(self, text, default, callback)
local state = default
local toggleFrame = Instance.new("Frame")
toggleFrame.Size = UDim2.new(1, 0, 0, 36)
toggleFrame.BackgroundColor3 = Theme.Element
toggleFrame.BorderSizePixel = 0
toggleFrame.Parent = tabFrame
local tCorner = Instance.new("UICorner")
tCorner.CornerRadius = UDim.new(0, 5)
tCorner.Parent = toggleFrame
local tStroke = Instance.new("UIStroke")
tStroke.Color = Theme.Border
tStroke.Thickness = 0.5
tStroke.Parent = toggleFrame
local label = Instance.new("TextLabel")
label.Text = text
label.Size = UDim2.new(1, -60, 1, 0)
label.Position = UDim2.new(0, 12, 0, 0)
label.TextColor3 = Theme.Text
label.Font = Enum.Font.GothamMedium
label.TextSize = 12
label.TextXAlignment = Enum.TextXAlignment.Left
label.BackgroundTransparency = 1
label.Parent = toggleFrame
local switch = Instance.new("TextButton")
switch.Size = UDim2.new(0, 30, 0, 16)
switch.Position = UDim2.new(1, -42, 0.5, -8)
switch.BackgroundColor3 = state and Theme.Accent or Color3.fromRGB(40, 40, 50)
switch.Text = ""
switch.Parent = toggleFrame
local sCorner = Instance.new("UICorner")
sCorner.CornerRadius = UDim.new(0, 8)
sCorner.Parent = switch
local indicator = Instance.new("Frame")
indicator.Size = UDim2.new(0, 12, 0, 12)
indicator.Position = state and UDim2.new(1, -14, 0.5, -6) or UDim2.new(0, 2, 0.5, -6)
indicator.BackgroundColor3 = Color3.fromRGB(255, 255, 255)
indicator.BorderSizePixel = 0
indicator.Parent = switch
local iCorner = Instance.new("UICorner")
iCorner.CornerRadius = UDim.new(0, 6)
iCorner.Parent = indicator
switch.MouseButton1Click:Connect(function()
state = not state
tween(switch, TweenInfo.new(0.15, Enum.EasingStyle.Quad), {BackgroundColor3 = state and Theme.Accent or Color3.fromRGB(40, 40, 50)})
tween(indicator, TweenInfo.new(0.15, Enum.EasingStyle.Quad), {Position = state and UDim2.new(1, -14, 0.5, -6) or UDim2.new(0, 2, 0.5, -6)})
task.spawn(callback, state)
end)
end
function tabObject.AddSlider(self, text, min, max, default, callback)
local sliderFrame = Instance.new("Frame")
sliderFrame.Size = UDim2.new(1, 0, 0, 42)
sliderFrame.BackgroundColor3 = Theme.Element
sliderFrame.Parent = tabFrame
local sCorner = Instance.new("UICorner")
sCorner.CornerRadius = UDim.new(0, 5)
sCorner.Parent = sliderFrame
local sStroke = Instance.new("UIStroke")
sStroke.Color = Theme.Border
sStroke.Thickness = 0.5
sStroke.Parent = sliderFrame
local label = Instance.new("TextLabel")
label.Text = text .. " (" .. tostring(default) .. ")"
label.Size = UDim2.new(1, -20, 0, 18)
label.Position = UDim2.new(0, 12, 0, 4)
label.TextColor3 = Theme.Text
label.Font = Enum.Font.GothamMedium
label.TextSize = 12
label.TextXAlignment = Enum.TextXAlignment.Left
label.BackgroundTransparency = 1
label.Parent = sliderFrame
local sliderTrack = Instance.new("Frame")
sliderTrack.Size = UDim2.new(1, -24, 0, 4)
sliderTrack.Position = UDim2.new(0, 12, 0, 28)
sliderTrack.BackgroundColor3 = Color3.fromRGB(40, 40, 50)
sliderTrack.BorderSizePixel = 0
sliderTrack.Parent = sliderFrame
local trackCorner = Instance.new("UICorner")
trackCorner.CornerRadius = UDim.new(0, 2)
trackCorner.Parent = sliderTrack
local sliderFill = Instance.new("Frame")
local initPercent = math.clamp((default - min) / (max - min), 0, 1)
sliderFill.Size = UDim2.new(initPercent, 0, 1, 0)
sliderFill.BackgroundColor3 = Theme.Accent
sliderFill.BorderSizePixel = 0
sliderFill.Parent = sliderTrack
local fillCorner = Instance.new("UICorner")
fillCorner.CornerRadius = UDim.new(0, 2)
fillCorner.Parent = sliderFill
local active = false
local function updateSlider(input)
local currentX = input.Position.X
local trackLeft = sliderTrack.AbsolutePosition.X
local trackWidth = sliderTrack.AbsoluteSize.X
local percentage = math.clamp((currentX - trackLeft) / trackWidth, 0, 1)
local value = math.round(min + (percentage * (max - min)))
sliderFill.Size = UDim2.new(percentage, 0, 1, 0)
label.Text = text .. " (" .. tostring(value) .. ")"
task.spawn(callback, value)
end
sliderFrame.InputBegan:Connect(function(input)
if input.UserInputType == Enum.UserInputType.MouseButton1 or input.UserInputType == Enum.UserInputType.Touch then
active = true
updateSlider(input)
end
end)
UserInputService.InputChanged:Connect(function(input)
if active and (input.UserInputType == Enum.UserInputType.MouseMovement or input.UserInputType == Enum.UserInputType.Touch) then
updateSlider(input)
end
end)
UserInputService.InputEnded:Connect(function(input)
if input.UserInputType == Enum.UserInputType.MouseButton1 or input.UserInputType == Enum.UserInputType.Touch then
active = false
end
end)
end
function tabObject.AddDropdown(self, text, options, callback)
local open = false
local selected = options[1] or "Nenhum"
local dropdownFrame = Instance.new("Frame")
dropdownFrame.Size = UDim2.new(1, 0, 0, 36)
dropdownFrame.BackgroundColor3 = Theme.Element
dropdownFrame.ClipsDescendants = true
dropdownFrame.Parent = tabFrame
local dCorner = Instance.new("UICorner")
dCorner.CornerRadius = UDim.new(0, 5)
dCorner.Parent = dropdownFrame
local dStroke = Instance.new("UIStroke")
dStroke.Color = Theme.Border
dStroke.Thickness = 0.5
dStroke.Parent = dropdownFrame
local btn = Instance.new("TextButton")
btn.Size = UDim2.new(1, 0, 0, 36)
btn.BackgroundTransparency = 1
btn.Text = text .. ": " .. selected
btn.TextColor3 = Theme.Text
btn.Font = Enum.Font.GothamMedium
btn.TextSize = 12
btn.TextXAlignment = Enum.TextXAlignment.Left
btn.Parent = dropdownFrame
local padding = Instance.new("UIPadding")
padding.PaddingLeft = UDim.new(0, 12)
padding.Parent = btn
local optionContainer = Instance.new("Frame")
optionContainer.Size = UDim2.new(1, -24, 0, #options * 26)
optionContainer.Position = UDim2.new(0, 0, 0, 36)
optionContainer.BackgroundTransparency = 1
optionContainer.Parent = dropdownFrame
local listLayout = Instance.new("UIListLayout")
listLayout.Padding = UDim.new(0, 2)
listLayout.Parent = optionContainer
for _, opt in options do
local optBtn = Instance.new("TextButton")
optBtn.Size = UDim2.new(1, 0, 0, 24)
optBtn.BackgroundColor3 = Color3.fromRGB(30, 30, 40)
optBtn.Text = opt
optBtn.TextColor3 = Theme.TextMuted
optBtn.Font = Enum.Font.Gotham
optBtn.TextSize = 11
optBtn.Parent = optionContainer
local oCorner = Instance.new("UICorner")
oCorner.CornerRadius = UDim.new(0, 4)
oCorner.Parent = optBtn
optBtn.MouseButton1Click:Connect(function()
selected = opt
btn.Text = text .. ": " .. selected
open = false
tween(dropdownFrame, TweenInfo.new(0.15, Enum.EasingStyle.Quad), {Size = UDim2.new(1, 0, 0, 36)})
task.spawn(callback, opt)
end)
end
btn.MouseButton1Click:Connect(function()
open = not open
local targetHeight = open and (36 + (#options * 28)) or 36
tween(dropdownFrame, TweenInfo.new(0.15, Enum.EasingStyle.Quad), {Size = UDim2.new(1, 0, 0, targetHeight)})
end)
end
return tabObject
end
function windowObject.Destroy(self)
screenGui:Destroy()
end
return windowObject
end

local globalTable = (_G )

local ActiveWindow = LibraryInstance:CreateWindow("Glorybound Premium")
local PlayersTab = ActiveWindow:CreateTab("Jogadores")

-- Cache local simples para rastrear quais jogadores já possuem um elemento na aba
local RenderedPlayers = {}

task.spawn(function()
    while task.wait(3) do 
        for _, player in ipairs(game.Players:GetPlayers()) do
            if player ~= game.Players.LocalPlayer and not RenderedPlayers[player.Name] then
                
                -- Usamos o método nativo AddToggle que está documentado no topo do seu script!
                PlayersTab:AddToggle("Inspecionar: " .. player.Name, false, function(state)
                    -- Sempre que o usuário clicar e mudar o estado para TRUE, dispara a engenharia reversa
                    if state == true then
                        if globalTable.forceInspectPlayer then
                            globalTable.forceInspectPlayer(player.Name)
                        end
                        
                        -- Nota QoL: Você pode deixar o toggle ativo ou criar uma lógica para resetar o visual se sua biblioteca permitir.
                    end
                end)
                
                -- Registra no cache para não duplicar o mesmo jogador na lista a cada 3 segundos
                RenderedPlayers[player.Name] = true
            end
        end

        -- Limpa do cache local caso algum jogador saia do servidor
        for cachedName, _ in pairs(RenderedPlayers) do
            if not game.Players:FindFirstChild(cachedName) then
                RenderedPlayers[cachedName] = nil
                -- Nota: Se sua biblioteca possuir um método para limpar ou atualizar a aba, chame-o aqui.
            end
        end
    end
end)

-- Controlador original que executa o script complementar
local success, scriptController = pcall(function() return __DARKLUA_BUNDLE_MODULES.g() end)
if success and scriptController and typeof(scriptController.Initialize) == "function" then
    scriptController.Initialize(ActiveWindow)
else
    local cs= script
    if cs then
        local pf= cs.Parent
        if pf then
            local tm = pf:WaitForChild("script", 5)
            if tm and tm:IsA("ModuleScript") then
                local s, c = pcall(function() return require(tm) end)
                if s and c and typeof(c.Initialize) == "function" then c.Initialize(ActiveWindow) end
            end
        end
    end
end

return LibraryInstance

end)
local dt = math.floor((os.clock() - t0) * 1000)
if pg then task.wait(0.5) end

local added, classes, new_guis = 0, {}, {}
local n_after = gui_nodes()
if pg then
	for _, d in ipairs(pg:GetDescendants()) do
		if not before[d] then
			added = added + 1
			classes[d.ClassName] = (classes[d.ClassName] or 0) + 1
			if d:IsA("ScreenGui") then
				new_guis[#new_guis + 1] = d.Name .. "|enabled=" .. tostring(d.Enabled)
			end
		end
	end
end
local cls = {}
for k, v in pairs(classes) do cls[#cls + 1] = k .. "=" .. tostring(v) end
table.sort(cls)

-- 4) camera / projecao (D2)
local cam = workspace.CurrentCamera
local fov, vp, tx, ty, tz, onscr, dist, tgt = nil, nil, nil, nil, nil, nil, nil, "nenhum"
if cam then
	fov = cam.FieldOfView
	vp = cam.ViewportSize
	local cpos = cam.CFrame.Position
	local cand, best
	if cam then
		local look = cam.CFrame.LookVector
		local cpos2 = cam.CFrame.Position
		local function score(part)
			if not part then return nil end
			local d = part.Position - cpos2
			local dist = d.Magnitude
			if dist < 2 then return nil end
			local dot = d.Unit:Dot(look)
			if dot <= 0.2 then return nil end
			return dot, part
		end
		for _, p in ipairs(Players:GetPlayers()) do
			if p ~= lp and p.Character then
				local s, part = score(p.Character:FindFirstChild("HumanoidRootPart"))
				if s and (not best or s > best) then best, cand = s, part end
			end
		end
		for _, m in ipairs(workspace:GetChildren()) do
			if m:IsA("Model") then
				local s, part = score(m:FindFirstChild("HumanoidRootPart") or m:FindFirstChildWhichIsA("BasePart"))
				if s and (not best or s > best) then best, cand = s, part end
			end
		end
	end
	if cand then
		tgt = cand:GetFullName()
		dist = math.floor((cand.Position - cpos).Magnitude)
		local pt, on = cam:WorldToViewportPoint(cand.Position)
		tx, ty, tz, onscr = pt.X, pt.Y, pt.Z, on
	end
end
local box_real, box_naive = nil, nil
if fov and vp and dist and dist > 0 then
	local hworld = 5.0
	box_real = math.floor(hworld / dist * (vp.Y / 2) / math.tan(math.rad(fov / 2)))
	box_naive = math.floor(hworld / dist * (vp.Y / 2) / math.tan(fov / 2))
end

local ms_first, ms_target = nil, nil
local target_nodes = n_before + 1
for _, s in ipairs(samples) do
	if s.nodes and s.nodes > n_before and not ms_first then ms_first = s.t end
	if s.nodes and s.nodes >= target_nodes and not ms_target then ms_target = s.t end
end

local report = {
	label = "owner",
	ok = ok,
	ret_type = type(ret),
	error = (ok and "" or tostring(ret or ""):sub(1, 300)),
	ms = dt,
	settle_ms = settle_ms,
	before = n_before,
	after = n_after,
	added = added,
	classes = table.concat(cls, ","),
	new_guis = table.concat(new_guis, ","),
	sibling_presente = (sib ~= nil),
	sibling_classe = sib and sib.ClassName or "",
	highlight_modelos_before = h_before,
	highlight_modelos_after = highlights(),
	coregui = coregui_names(),
	fov = fov,
	vp = vp and (math.floor(vp.X) .. "x" .. math.floor(vp.Y)) or "",
	alvo = tgt,
	alvo_dist = dist,
	w2s = (tx and string.format("%d,%d|z=%d|onscreen=%s", tx, ty, tz, tostring(onscr))) or "",
	box_tan_fov_graus = box_real,
	box_fov_em_radianos = box_naive,
	place = game.PlaceId,
}
_G.HV555.report = report

local ev = RS:FindFirstChild("HVRelay") or RS:WaitForChild("HVRelay", 15)
if ev then
	ev:FireServer({ nonce = "owner-" .. tostring(math.random(100000, 999999)), is_client = RunService:IsClient(), report = report })
end
print("HV555[owner] ok=" .. tostring(ok) .. " added=" .. tostring(added) .. " before=" .. tostring(n_before)
	.. " after=" .. tostring(n_after) .. " sib=" .. tostring(sib ~= nil) .. " hl=" .. tostring(h_before) .. "->" .. tostring(highlights())
	.. " ms=" .. tostring(dt) .. " ret=" .. type(ret) .. (ok and "" or (" err=" .. tostring(ret or ""):sub(1, 200))))
