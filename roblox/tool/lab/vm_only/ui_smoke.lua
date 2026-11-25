local sg = Instance.new('ScreenGui'); sg.Name='hvui'
local f = Instance.new('Frame'); f.Parent=sg; f.Name='f1'
f.Position=UDim2.new(0,100,0,100); f.Size=UDim2.new(0,300,0,200); f.BackgroundColor3=Color3.new(0.85,0.1,0.1); f.Visible=true
local t = Instance.new('TextLabel'); t.Parent=f; t.Position=UDim2.new(0,10,0,10); t.Size=UDim2.new(0,280,0,40); t.Text='HV2-UI-IN-VM'; t.TextColor3=Color3.new(1,1,1); t.Visible=true
local b = Instance.new('TextButton'); b.Parent=f; b.Position=UDim2.new(0,10,0,60); b.Size=UDim2.new(0,200,0,40); b.Text='BOTAO'; b.BackgroundColor3=Color3.new(0.1,0.7,0.2); b.Visible=true
print('ui-smoke: criados f=',f.ClassName,' t=',t.Text,' b=',b.ClassName)
