print('[draw-test] ok — anchor por viewport')
local cam = workspace.CurrentCamera

function ontick()
    local vp = cam.ViewportSize
    _G.__t = _G.__t or Drawing.new("Text")
    _G.__s = _G.__s or Drawing.new("Square")
    _G.__l = _G.__l or Drawing.new("Line")
    local t, s, l = _G.__t, _G.__s, _G.__l

    t.Text = string.format("HV-1 DRAWING OK  (vp %.0fx%.0f)", vp.X, vp.Y)
    t.Position = Vector2.new(vp.X / 2, 60)
    t.Size = 24
    t.Color = Color3.fromRGB(80, 255, 120)
    t.Center = true
    t.Outline = true
    t.Visible = true

    s.Position = Vector2.new(vp.X / 2 - 80, 100)
    s.Size = Vector2.new(160, 50)
    s.Color = Color3.fromRGB(120, 200, 255)
    s.Filled = false
    s.Thickness = 2
    s.Visible = true

    l.From = Vector2.new(vp.X / 2, 170)
    l.To = Vector2.new(vp.X / 2, 260)
    l.Color = Color3.fromRGB(255, 80, 80)
    l.Thickness = 3
    l.Visible = true
end
