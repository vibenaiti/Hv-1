-- ui_c2_driver.lua — P2/ALVO B: driver local sobre lib/windui.lua (0 GetObjects; 1.35 MB minificado).
-- API medida: aa.CreateWindow(self, config) na L39786. pcalls internos para medir sem derrubar.
local src = readfile("C:/hv/corpus/lib/windui.lua")
print("hv2-c2: readfile bytes=" .. tostring(src and #src))
local ok, WindUI = pcall(function() return loadstring(src)() end)
print("hv2-c2: load ok=" .. tostring(ok) .. " tipo=" .. tostring(type(WindUI)))
if not ok then error("load windui falhou: " .. tostring(WindUI)) end
local ok2, W = pcall(function() return WindUI:CreateWindow({Title = "HV2 UI Test", Folder = "HV2"}) end)
print("hv2-c2: CreateWindow ok=" .. tostring(ok2) .. " W=" .. tostring(W ~= nil) .. " err=" .. tostring(ok2 and "n/a" or W))
if ok2 and W then
    local ok3, err3 = pcall(function()
        local T = W:Tab({Title = "Test"})
        if T then
            if T.Paragraph then T:Paragraph({Title = "UI rodando dentro da VM"}) end
            if T.Button then T:Button({Title = "Botao", Callback = function() end}) end
        end
    end)
    print("hv2-c2: widgets ok=" .. tostring(ok3) .. " err=" .. tostring(ok3 and "n/a" or err3))
end
print("hv2-c2: driver completo")
