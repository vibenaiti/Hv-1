--!strict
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

type EntityType = "NPC" | "Monster" | "Player"
type VisualsSystem = {
	ESPActive: boolean,
	FullBrightActive: boolean,
	EntitiesConnection: RBXScriptConnection?,
	ESPFolder: Folder,
	ToggleESP: (boolean) -> (),
	ToggleFullBright: (boolean) -> (),
	ClassifyEntity: (Model) -> EntityType,
	Unload: () -> ()
}

local LocalPlayer = Players.LocalPlayer
local Visuals: VisualsSystem = {
	ESPActive = false,
	FullBrightActive = false,
	EntitiesConnection = nil,
	ESPFolder = nil :: any,
	ToggleESP = nil :: any,
	ToggleFullBright = nil :: any,
	ClassifyEntity = nil :: any,
	Unload = nil :: any
}

-- Inicializa container seguro que não colide na CoreGui
local function getESPFolder(): Folder
	local folder = espContainer():FindFirstChild("Glorybound_ESP_Cache")
	if not folder then
		folder = Instance.new("Folder")
		folder.Name = "Glorybound_ESP_Cache"
		folder.Parent = espContainer()
	end
	return folder :: Folder
end
Visuals.ESPFolder = getESPFolder()

-- 🎯 RESOLUÇÃO DO SCANNER DE NPC / CLASSIFIER DE ENTIDADES CORRIGIDO
function Visuals.ClassifyEntity(model: Model): EntityType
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

local function applyESP(model: Model)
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

function Visuals.ToggleESP(value: boolean): ()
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

function Visuals.ToggleFullBright(value: boolean): ()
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


function Visuals.Unload(): ()
	Visuals.ToggleESP(false)
	Visuals.FullBrightActive = false
end

return Visuals
