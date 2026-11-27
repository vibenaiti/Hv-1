--!strict
-- src/script.luau

-- Extensões explícitas necessárias para o bundler do Darklua
local Farm = require("./farm.luau")
local Combat = require("./combate.luau")
local Visuals = require("./visuals.luau")
local Logger = require("./debug.luau")
local DPS = require("./dps.luau")

local Controller = {}
local currentMeterFrame: Frame? = nil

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
function Controller.Initialize(Window: any)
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
						local screenContent = content:FindFirstChild("Screen_Content", true) :: ScrollingFrame?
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
