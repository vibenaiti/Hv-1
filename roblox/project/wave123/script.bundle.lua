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
end function __DARKLUA_BUNDLE_MODULES.f()local v=__DARKLUA_BUNDLE_MODULES.cache.f if not v then v={c=__modImpl()}__DARKLUA_BUNDLE_MODULES.cache.f=v end return v.c end end end--!strict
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
