-- ui_c1_driver.lua — P2/ALVO A: driver local sobre lib/RayVoid.lua (offline, deterministico).
-- Espelha Hub.lua L74-88 trocando HttpGet por readfile (a VM expoe readfile/loadstring, stage>=6).
local src = readfile("C:/hv/corpus/lib/RayVoid.lua")
if not src then error("readfile RayVoid falhou") end
print("hv2-c1: readfile ok bytes=" .. tostring(#src))
local Ui = loadstring(src)()
if not Ui then error("loadstring RayVoid retornou nil") end
print("hv2-c1: lib carregada")
Ui:SetScriptName("HV2-UI-Test")
Ui:MainCredit()
local W = Ui:CreateWindow({Name="HV2 UI Test", LoadingTitle="HV2", LoadingSubtitle="vm-only",
  ConfigurationSaving={Enabled=false}, Discord={Enabled=false}, KeySystem=false})
print("hv2-c1: CreateWindow ok=" .. tostring(W ~= nil))
local T = W:CreateTab("Test", 4483362458)
T:CreateSection("HV2")
T:CreateLabel("UI rodando dentro da VM")
T:CreateButton({Name="Botao", Callback=function() end})
print("hv2-c1: driver completo")
